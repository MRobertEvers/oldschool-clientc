#include "varp_manager.h"
#include "mem/torirs_mem.h"

#include <stdio.h>

#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

struct DatCursor
{
    const uint8_t* data;
    size_t size;
    size_t pos;
};

static int
dat_g1(struct DatCursor* c)
{
    assert(c->pos < c->size);
    return c->data[c->pos++];
}

static int
dat_g2(struct DatCursor* c)
{
    assert(c->pos + 1 < c->size);
    int hi = c->data[c->pos++];
    int lo = c->data[c->pos++];
    return (hi << 8) | lo;
}

static int
dat_g4(struct DatCursor* c)
{
    assert(c->pos + 3 < c->size);
    int b0 = c->data[c->pos++];
    int b1 = c->data[c->pos++];
    int b2 = c->data[c->pos++];
    int b3 = c->data[c->pos++];
    return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
}

static void
dat_skip_cstring(struct DatCursor* c)
{
    while( c->pos < c->size )
    {
        if( c->data[c->pos++] == 0 || c->data[c->pos - 1] == '\n' )
            break;
    }
}

static void
notify_change(
    struct VarPManager* mgr,
    int varp_id)
{
    if( mgr->change_fn )
        mgr->change_fn(mgr->change_userdata, varp_id);
}

/* Server-applied update. Distinct from notify_change: only these reach the
 * widget var-transmit dispatch (see VarPManager_ServerUpdateFn). */
static void
notify_server_update(
    struct VarPManager* mgr,
    int varp_id)
{
    if( mgr->server_update_fn )
        mgr->server_update_fn(mgr->server_update_userdata, varp_id);
}

static bool
alloc_var_arrays(
    struct VarPManager* mgr,
    int count)
{
    ToriMem_Free(ToriMem_Session(), mgr->var);
    ToriMem_Free(ToriMem_Session(), mgr->var_serv);
    mgr->var = NULL;
    mgr->var_serv = NULL;

    if( count <= 0 )
        return true;

    mgr->var = ToriMem_Calloc(ToriMem_Session(), (size_t)count, sizeof(int));
    mgr->var_serv = ToriMem_Calloc(ToriMem_Session(), (size_t)count, sizeof(int));
    assert(mgr->var);
    assert(mgr->var_serv);
    return true;
}

int
VarPManager_SlotHigh(
    const struct VarPManager* mgr,
    int id)
{
    int lo = 0;
    int hi = mgr->varp_high_count - 1;

    assert(mgr->varp_high_ids);
    while( lo <= hi )
    {
        int mid = lo + (hi - lo) / 2;

        if( mgr->varp_high_ids[mid] == id )
            return mgr->varp_direct_count + mid;
        if( mgr->varp_high_ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

int
VarPManager_IdAtSlot(
    const struct VarPManager* mgr,
    int slot)
{
    assert(mgr);
    assert(slot >= 0);
    assert(slot < mgr->varp_count);
    if( slot < mgr->varp_direct_count )
        return VarPManager_Slot(mgr, slot) == slot ? slot : -1;
    return mgr->varp_high_ids[slot - mgr->varp_direct_count];
}

void
VarPManager_Fault(
    const struct VarPManager* mgr,
    int id,
    const char* source)
{
    assert(mgr);
    assert(source);
    TORIRS_ERR("varp: %s names varp %d, which the cache does not declare (%d direct, %d wide): "
               "dropped\n",
               source, id, mgr->varp_direct_count, mgr->varp_high_count);
    assert(!"a varp the cache does not declare (VarPManager_Fault)");
}

/*
 * Rev 241 keeps a varp's int and long values in separate arrays and a per-varp
 * flag saying which one is live (deob Statics.field4357): VARP_LONG and the
 * long opcodes 64/65 set it, VARP_SMALL/LARGE and the int opcode 2 clear it, and
 * VARP_SYNC restores whichever arm the flag names. The reference's opcode 1 (an
 * int READ) clears it too; GetVarp is const and on the hot path, so here only
 * int writes do.
 */
static inline bool
varp_holds_long(
    const struct VarPManager* mgr,
    int slot)
{
    return slot < mgr->var_long_count && mgr->var_long_set[slot];
}

static inline void
varp_mark_int(
    struct VarPManager* mgr,
    int slot)
{
    if( slot < mgr->var_long_count )
        mgr->var_long_set[slot] = 0;
}

static bool
apply_varp_value(
    struct VarPManager* mgr,
    int variable,
    int value,
    const char* source)
{
    int slot = VarPManager_Slot(mgr, variable);

    if( slot < 0 )
    {
        VarPManager_Fault(mgr, variable, source);
        return false;
    }
    varp_mark_int(mgr, slot);
    mgr->var_serv[slot] = value;

    if( mgr->var[slot] != value )
    {
        mgr->var[slot] = value;
        notify_change(mgr, variable);
    }

    /* Outside the equality check on purpose: the reference records the id in its
     * changed-varp ring for every server update, so a redundant resend still
     * re-runs the hooks that list it. */
    notify_server_update(mgr, variable);
    return true;
}

static void
decode_varp_type(
    struct VarPType* out,
    struct DatCursor* c)
{
    memset(out, 0, sizeof(*out));

    while( 1 )
    {
        int opcode = dat_g1(c);
        if( opcode == 0 )
            break;

        switch( opcode )
        {
        case 1:
        case 2:
            (void)dat_g1(c);
            break;
        case 3:
        case 4:
        case 6:
        case 8:
        case 11:
            break;
        case 5:
            out->clientcode = dat_g2(c);
            break;
        case 7:
            (void)dat_g4(c);
            break;
        case 10:
            dat_skip_cstring(c);
            break;
        default:
            break;
        }
    }
}

static void
decode_varbit_type(
    struct VarBitType* out,
    struct DatCursor* c)
{
    memset(out, 0, sizeof(*out));
    out->basevar = -1;

    while( 1 )
    {
        int opcode = dat_g1(c);
        if( opcode == 0 )
            break;

        switch( opcode )
        {
        case 1:
            out->basevar = dat_g2(c);
            out->startbit = dat_g1(c);
            out->endbit = dat_g1(c);
            break;
        case 10:
            dat_skip_cstring(c);
            break;
        default:
            break;
        }
    }
}

void
VarPManager_Init(struct VarPManager* mgr)
{
    assert(mgr);
    memset(mgr, 0, sizeof(*mgr));

    for( int i = 0; i < VARP_MANAGER_READBIT_MAX; i++ )
        mgr->readbit[i] = (int)((1u << i) - 1u); /* readbit[31]: 1 << 31 overflows an int */
}

void
VarPManager_Free(struct VarPManager* mgr)
{
    if( !mgr )
        return;

    ToriMem_Free(ToriMem_Session(), mgr->varp_types);
    mgr->varp_types = NULL;
    mgr->varp_type_count = 0;
    mgr->varp_count = 0;
    ToriMem_Free(ToriMem_Session(), mgr->varp_declared);
    ToriMem_Free(ToriMem_Session(), mgr->varp_high_ids);
    ToriMem_Free(ToriMem_Session(), mgr->varp_high_types);
    mgr->varp_declared = NULL;
    mgr->varp_high_ids = NULL;
    mgr->varp_high_types = NULL;
    mgr->varp_direct_count = 0;
    mgr->varp_high_count = 0;

    ToriMem_Free(ToriMem_Session(), mgr->varbit_types);
    mgr->varbit_types = NULL;
    mgr->varbit_count = 0;

    ToriMem_Free(ToriMem_Session(), mgr->var);
    mgr->var = NULL;

    ToriMem_Free(ToriMem_Session(), mgr->var_serv);
    mgr->var_serv = NULL;

    ToriMem_Free(ToriMem_Session(), mgr->var_long);
    ToriMem_Free(ToriMem_Session(), mgr->var_long_serv);
    ToriMem_Free(ToriMem_Session(), mgr->var_long_set);
    mgr->var_long = NULL;
    mgr->var_long_serv = NULL;
    mgr->var_long_set = NULL;
    mgr->var_long_count = 0;

    mgr->change_fn = NULL;
    mgr->change_userdata = NULL;
    mgr->server_update_fn = NULL;
    mgr->server_update_userdata = NULL;
    mgr->preview_count = 0;
}

/* Drop the installed map, the types and every value (the long arm too). */
static void
varp_map_clear(struct VarPManager* mgr)
{
    ToriMem_Free(ToriMem_Session(), mgr->varp_types);
    ToriMem_Free(ToriMem_Session(), mgr->varp_declared);
    ToriMem_Free(ToriMem_Session(), mgr->varp_high_ids);
    ToriMem_Free(ToriMem_Session(), mgr->varp_high_types);
    ToriMem_Free(ToriMem_Session(), mgr->var_long);
    ToriMem_Free(ToriMem_Session(), mgr->var_long_serv);
    ToriMem_Free(ToriMem_Session(), mgr->var_long_set);
    mgr->varp_types = NULL;
    mgr->varp_declared = NULL;
    mgr->varp_high_ids = NULL;
    mgr->varp_high_types = NULL;
    mgr->var_long = NULL;
    mgr->var_long_serv = NULL;
    mgr->var_long_set = NULL;
    mgr->var_long_count = 0;
    mgr->varp_type_count = 0;
    mgr->varp_direct_count = 0;
    mgr->varp_high_count = 0;
    mgr->varp_count = 0;
}

bool
VarPManager_SetVarpTypes(
    struct VarPManager* mgr,
    const struct VarPType* types,
    int count)
{
    assert(mgr);
    assert(count >= 0);
    assert(count == 0 || types);

    varp_map_clear(mgr);
    if( count > 0 )
    {
        mgr->varp_types =
            ToriMem_Alloc(ToriMem_Session(), (size_t)count * sizeof(struct VarPType));
        assert(mgr->varp_types);
        memcpy(mgr->varp_types, types, (size_t)count * sizeof(struct VarPType));
    }
    mgr->varp_type_count = count;
    mgr->varp_direct_count = count;
    mgr->varp_count = count;
    return alloc_var_arrays(mgr, count);
}

/* Ids below this are direct: one index, a bit for declared. */
#define VARP_MANAGER_DIRECT_MAX 65536

bool
VarPManager_SetVarpTypesDeclared(
    struct VarPManager* mgr,
    const int32_t* ids,
    const struct VarPType* types,
    int count)
{
    int direct = 0;
    int high = 0;

    assert(mgr);
    assert(count >= 0);
    assert(count == 0 || ids);
    assert(count == 0 || types);

    varp_map_clear(mgr);
    for( int i = 0; i < count; i++ )
    {
        assert(ids[i] >= 0);
        assert(i == 0 || ids[i] > ids[i - 1]);
        if( ids[i] < VARP_MANAGER_DIRECT_MAX )
            direct = ids[i] + 1;
        else
            high++;
    }

    if( direct > 0 )
    {
        mgr->varp_types = ToriMem_Calloc(ToriMem_Session(), (size_t)direct, sizeof(struct VarPType));
        mgr->varp_declared =
            ToriMem_Calloc(ToriMem_Session(), (size_t)(direct + 31) / 32, sizeof(uint32_t));
        assert(mgr->varp_types);
        assert(mgr->varp_declared);
    }
    if( high > 0 )
    {
        mgr->varp_high_ids = ToriMem_Alloc(ToriMem_Session(), (size_t)high * sizeof(int32_t));
        mgr->varp_high_types =
            ToriMem_Alloc(ToriMem_Session(), (size_t)high * sizeof(struct VarPType));
        assert(mgr->varp_high_ids);
        assert(mgr->varp_high_types);
    }
    for( int i = 0, h = 0; i < count; i++ )
    {
        if( ids[i] < VARP_MANAGER_DIRECT_MAX )
        {
            mgr->varp_types[ids[i]] = types[i];
            mgr->varp_declared[(unsigned)ids[i] >> 5] |= 1u << (ids[i] & 31);
        }
        else
        {
            mgr->varp_high_ids[h] = ids[i];
            mgr->varp_high_types[h] = types[i];
            h++;
        }
    }
    mgr->varp_type_count = direct;
    mgr->varp_direct_count = direct;
    mgr->varp_high_count = high;
    mgr->varp_count = direct + high;
    return alloc_var_arrays(mgr, mgr->varp_count);
}

bool
VarPManager_SetVarbitTypes(
    struct VarPManager* mgr,
    const struct VarBitType* types,
    int count)
{
    assert(mgr);
    assert(count >= 0);
    assert(count == 0 || types);

    ToriMem_Free(ToriMem_Session(), mgr->varbit_types);
    mgr->varbit_types = NULL;
    mgr->varbit_count = 0;

    if( count == 0 )
        return true;

    mgr->varbit_types = ToriMem_Alloc(ToriMem_Session(), (size_t)count * sizeof(struct VarBitType));
    assert(mgr->varbit_types);

    memcpy(mgr->varbit_types, types, (size_t)count * sizeof(struct VarBitType));
    mgr->varbit_count = count;
    return true;
}

bool
VarPManager_LoadVarpDat(
    struct VarPManager* mgr,
    const uint8_t* data,
    size_t size)
{
    assert(mgr);
    assert(data);

    struct DatCursor c = { .data = data, .size = size, .pos = 0 };
    int count = dat_g2(&c);

    struct VarPType* types = NULL;
    if( count > 0 )
    {
        types = ToriMem_Calloc(ToriMem_Session(), (size_t)count, sizeof(struct VarPType));
        assert(types);

        for( int i = 0; i < count; i++ )
            decode_varp_type(&types[i], &c);
    }

    /* As varbit.dat's below: a decode that stops short, or runs out, has the
     * shape of a record wrong. */
    if( c.pos != size )
        TORIRS_LOG("varp.dat: decoded %d types but consumed %zu of %zu bytes\n", count, c.pos, size);

    bool ok = VarPManager_SetVarpTypes(mgr, types, count);
    ToriMem_Free(ToriMem_Session(), types);
    return ok;
}

bool
VarPManager_LoadVarbitDat(
    struct VarPManager* mgr,
    const uint8_t* data,
    size_t size)
{
    assert(mgr);
    assert(data);

    struct DatCursor c = { .data = data, .size = size, .pos = 0 };
    int count = dat_g2(&c);

    struct VarBitType* types = NULL;
    if( count > 0 )
    {
        types = ToriMem_Calloc(ToriMem_Session(), (size_t)count, sizeof(struct VarBitType));
        assert(types);

        for( int i = 0; i < count; i++ )
            decode_varbit_type(&types[i], &c);
    }

    /*
     * The blob is self-describing only in its count, so a decode that stops short of
     * the end means the per-record shape is wrong — the same exact-consumption check
     * rscache uses, and the one the reference prints "varbit load mismatch" for. Warn
     * rather than fail: the types read so far are still usable.
     */
    if( c.pos != size )
        TORIRS_LOG("varbit.dat: decoded %d types but consumed %zu of %zu bytes\n",
            count,
            c.pos,
            size);

    bool ok = VarPManager_SetVarbitTypes(mgr, types, count);
    ToriMem_Free(ToriMem_Session(), types);
    return ok;
}

int
VarPManager_GetVarp(
    const struct VarPManager* mgr,
    int id)
{
    int slot;

    assert(mgr);
    slot = VarPManager_Slot(mgr, id);
    if( slot < 0 )
        return 0;
    return mgr->var[slot];
}

int
VarPManager_GetVarbit(
    const struct VarPManager* mgr,
    int id)
{
    assert(mgr);
    if( id < 0 || id >= mgr->varbit_count )
        return 0;

    const struct VarBitType* vb = &mgr->varbit_types[id];
    int slot = VarPManager_Slot(mgr, vb->basevar);
    if( slot < 0 )
        return 0;

    /*
     * `endbit` is inclusive, so the width is the difference plus one. Without the
     * +1 every varbit reads one bit too narrow and a single-bit varbit — the
     * commonest kind, and what `startbit == endbit` means — masks to zero and
     * always reads 0. The reference masks with `(1 << (msb - lsb + 1)) - 1`.
     */
    int bit_count = vb->endbit - vb->startbit + 1;
    if( bit_count <= 0 || bit_count >= VARP_MANAGER_READBIT_MAX )
        return 0;

    int mask = mgr->readbit[bit_count];
    return (mgr->var[slot] >> vb->startbit) & mask;
}

int
VarPManager_VarbitBaseVar(
    const struct VarPManager* mgr,
    int varbit_id)
{
    assert(mgr);
    if( varbit_id < 0 || varbit_id >= mgr->varbit_count )
        return -1;
    return mgr->varbit_types[varbit_id].basevar;
}

int
VarPManager_GetClientcode(
    const struct VarPManager* mgr,
    int id)
{
    assert(mgr);

    /* An id with no record drives no built-in behaviour, so report none. */
    int slot = VarPManager_Slot(mgr, id);

    if( slot < 0 )
        return 0;
    if( slot >= mgr->varp_direct_count )
        return mgr->varp_high_types[slot - mgr->varp_direct_count].clientcode;
    if( !mgr->varp_types || slot >= mgr->varp_type_count )
        return 0;
    return mgr->varp_types[slot].clientcode;
}

int
VarPManager_FindClientcode(
    const struct VarPManager* mgr,
    int clientcode)
{
    assert(mgr);
    assert(clientcode > 0);
    for( int i = 0; i < mgr->varp_type_count; i++ )
        if( mgr->varp_types[i].clientcode == clientcode )
            return i;
    for( int i = 0; i < mgr->varp_high_count; i++ )
        if( mgr->varp_high_types[i].clientcode == clientcode )
            return mgr->varp_high_ids[i];
    return -1;
}

void
VarPManager_SetChangeCallback(
    struct VarPManager* mgr,
    VarPManager_ChangeFn fn,
    void* userdata)
{
    assert(mgr);
    mgr->change_fn = fn;
    mgr->change_userdata = userdata;
}

void
VarPManager_SetServerUpdateCallback(
    struct VarPManager* mgr,
    VarPManager_ServerUpdateFn fn,
    void* userdata)
{
    assert(mgr);
    mgr->server_update_fn = fn;
    mgr->server_update_userdata = userdata;
}

bool
VarPManager_ApplySmall(
    struct VarPManager* mgr,
    int variable,
    int value)
{
    assert(mgr);
    return apply_varp_value(mgr, variable, value, "VARP_SMALL");
}

bool
VarPManager_ApplyLarge(
    struct VarPManager* mgr,
    int variable,
    int value)
{
    assert(mgr);
    return apply_varp_value(mgr, variable, value, "VARP_LARGE");
}

/* The long arm, slot-indexed like the int arm: allocated whole on its first
 * use, never grown. */
static void
ensure_long_arm(struct VarPManager* mgr)
{
    if( mgr->var_long_count == mgr->varp_count )
        return;
    assert(mgr->var_long_count == 0);
    mgr->var_long = ToriMem_Calloc(ToriMem_Session(), (size_t)mgr->varp_count, sizeof(int64_t));
    mgr->var_long_serv = ToriMem_Calloc(ToriMem_Session(), (size_t)mgr->varp_count, sizeof(int64_t));
    mgr->var_long_set = ToriMem_Calloc(ToriMem_Session(), (size_t)mgr->varp_count, 1);
    assert(mgr->var_long);
    assert(mgr->var_long_serv);
    assert(mgr->var_long_set);
    mgr->var_long_count = mgr->varp_count;
}

bool
VarPManager_ApplyLong(
    struct VarPManager* mgr,
    int variable,
    int64_t value)
{
    int slot;

    assert(mgr);
    slot = VarPManager_Slot(mgr, variable);
    if( slot < 0 )
    {
        VarPManager_Fault(mgr, variable, "VARP_LONG");
        return false;
    }
    ensure_long_arm(mgr);
    mgr->var_long_set[slot] = 1;
    mgr->var_long_serv[slot] = value;
    if( mgr->var_long[slot] != value )
    {
        mgr->var_long[slot] = value;
        notify_change(mgr, variable);
    }
    /* As VARP_LARGE: a resend still re-runs the hooks that list the id. */
    notify_server_update(mgr, variable);
    return true;
}

int64_t
VarPManager_GetVarpLong(
    struct VarPManager* mgr,
    int variable)
{
    int slot;

    assert(mgr);
    slot = VarPManager_Slot(mgr, variable);
    if( slot < 0 )
    {
        VarPManager_Fault(mgr, variable, "a CS2 long read (op 64)");
        return 0;
    }
    ensure_long_arm(mgr);
    mgr->var_long_set[slot] = 1;
    return mgr->var_long[slot];
}

void
VarPManager_SetVarpLongOptimistic(
    struct VarPManager* mgr,
    int variable,
    int64_t value)
{
    int slot;

    assert(mgr);
    slot = VarPManager_Slot(mgr, variable);
    if( slot < 0 )
    {
        VarPManager_Fault(mgr, variable, "a CS2 long write (op 65)");
        return;
    }
    ensure_long_arm(mgr);
    mgr->var_long_set[slot] = 1;
    if( mgr->var_long[slot] != value )
    {
        mgr->var_long[slot] = value;
        notify_change(mgr, variable);
    }
}

void
VarPManager_SetVarpOptimistic(
    struct VarPManager* mgr,
    int variable,
    int value)
{
    int slot;

    assert(mgr);
    slot = VarPManager_Slot(mgr, variable);
    if( slot < 0 )
    {
        VarPManager_Fault(mgr, variable, "a client write (CS2, a button, the agent)");
        return;
    }
    varp_mark_int(mgr, slot);
    if( mgr->var[slot] != value )
    {
        mgr->var[slot] = value;
        notify_change(mgr, variable);
    }
}

void
VarPManager_SetVarbitOptimistic(
    struct VarPManager* mgr,
    int varbit_id,
    int value)
{
    assert(mgr);
    if( varbit_id < 0 || varbit_id >= mgr->varbit_count )
        return;

    const struct VarBitType* vb = &mgr->varbit_types[varbit_id];
    int slot = VarPManager_Slot(mgr, vb->basevar);
    if( slot < 0 )
    {
        VarPManager_Fault(mgr, vb->basevar, "a varbit write's base varp");
        return;
    }

    /* Inclusive `endbit`, as in GetVarbit — the two must agree or a written
     * varbit reads back as a different value. */
    int bit_count = vb->endbit - vb->startbit + 1;
    if( bit_count <= 0 || bit_count >= VARP_MANAGER_READBIT_MAX )
        return;

    int mask = mgr->readbit[bit_count];
    int base_val = mgr->var[slot];
    /* In uint32_t: a varbit ending at bit 31 (varb62, varb78) shifts its
     * mask into the sign bit, which is undefined for an int. */
    int cleared = (int)((uint32_t)base_val & ~((uint32_t)mask << vb->startbit));
    int updated = (int)((uint32_t)cleared | ((uint32_t)(value & mask) << vb->startbit));
    VarPManager_SetVarpOptimistic(mgr, vb->basevar, updated);
}

void
VarPManager_ApplySync(struct VarPManager* mgr)
{
    VarPManager_ApplySyncEach(mgr, NULL, NULL);
}

void
VarPManager_ApplySyncEach(
    struct VarPManager* mgr,
    VarPManager_ServerUpdateFn each,
    void* each_userdata)
{
    assert(mgr);

    /* By slot; the callbacks hear the id. An undeclared direct slot holds 0
     * in both arrays, so it is never restored. */
    for( int i = 0; i < mgr->varp_count; i++ )
    {
        if( !varp_holds_long(mgr, i) && mgr->var[i] != mgr->var_serv[i] )
        {
            int const id = VarPManager_IdAtSlot(mgr, i);

            mgr->var[i] = mgr->var_serv[i];
            notify_change(mgr, id);
            notify_server_update(mgr, id);
            if( each )
                each(each_userdata, id);
        }
    }
    for( int i = 0; i < mgr->var_long_count; i++ )
    {
        if( mgr->var_long_set[i] && mgr->var_long[i] != mgr->var_long_serv[i] )
        {
            int const id = VarPManager_IdAtSlot(mgr, i);

            mgr->var_long[i] = mgr->var_long_serv[i];
            notify_change(mgr, id);
            notify_server_update(mgr, id);
            if( each )
                each(each_userdata, id);
        }
    }
}

void
VarPManager_ResetAll(struct VarPManager* mgr)
{
    assert(mgr);

    for( int i = 0; i < mgr->varp_count; i++ )
    {
        mgr->var_serv[i] = 0;
        if( mgr->var[i] != 0 )
        {
            mgr->var[i] = 0;
            notify_change(mgr, VarPManager_IdAtSlot(mgr, i));
        }
    }
    for( int i = 0; i < mgr->var_long_count; i++ )
    {
        mgr->var_long_serv[i] = 0;
        mgr->var_long_set[i] = 0;
        if( mgr->var_long[i] != 0 )
        {
            mgr->var_long[i] = 0;
            notify_change(mgr, VarPManager_IdAtSlot(mgr, i));
        }
    }

    /* Reference: the reset handler advances the changed-varp counter by the ring
     * size (`field1031 += 32`), which every widget reads as "more changes than I
     * can enumerate" and fires unconditionally. -1 is our spelling of that. */
    notify_server_update(mgr, -1);
}

int
VarPManager_ResolveTransform(
    const struct VarPManager* mgr,
    const int* transforms,
    int transform_count,
    int transform_varbit,
    int transform_varp)
{
    assert(mgr);

    if( transform_count <= 0 )
        return -1;
    assert(transforms);

    int transform_index = -1;
    int previewed = 0;

    /* The editor's preview of exactly the var this table is keyed on wins;
     * the key is the same one the resolve below would read. */
    for( int i = 0; i < mgr->preview_count; i++ )
    {
        const struct VarPManagerPreview* p = &mgr->preview[i];
        if( transform_varbit != -1 ? (p->is_varbit && p->id == transform_varbit)
                                   : (transform_varp != -1 && !p->is_varbit && p->id == transform_varp) )
        {
            transform_index = p->value;
            previewed = 1;
            break;
        }
    }
    if( !previewed && transform_varbit != -1 )
        transform_index = VarPManager_GetVarbit(mgr, transform_varbit);
    else if( !previewed && transform_varp != -1 )
        transform_index = VarPManager_GetVarp(mgr, transform_varp);

    /* -1 is a real positional entry: it means this loc/NPC is hidden for that
     * value. Falling through to the fallback here made internal `multinpcN=-1`
     * slots show the fallback form instead, which is especially visible when
     * two players are at different quest stages. */
    if( transform_index >= 0 && transform_index < transform_count - 1 )
        return transforms[transform_index];

    return transforms[transform_count - 1];
}


/** The varp the wire carries for a previewed var, or -1 when a varbit's
 *  type is not loaded. */
static int
preview_base_varp(
    const struct VarPManager* mgr,
    const struct VarPManagerPreview* entry)
{
    if( !entry->is_varbit )
        return entry->id;
    if( entry->id < 0 || entry->id >= mgr->varbit_count )
        return -1;
    return mgr->varbit_types[entry->id].basevar;
}

int
VarPManager_SetPreview(
    struct VarPManager* mgr,
    const struct VarPManagerPreview* entries,
    int count)
{
    struct VarPManagerPreview old[VARP_MANAGER_PREVIEW_MAX];
    int old_count;
    int announced[2 * VARP_MANAGER_PREVIEW_MAX];
    int announced_count = 0;

    assert(mgr);
    assert(count >= 0);
    assert(count <= VARP_MANAGER_PREVIEW_MAX);
    assert(entries || count == 0);

    old_count = mgr->preview_count;
    memcpy(old, mgr->preview, sizeof(old));
    if( count > 0 )
        memcpy(mgr->preview, entries, sizeof(entries[0]) * (size_t)count);
    mgr->preview_count = count;

    /* Announce each base varp once, the old entries' (a var leaving the
     * preview resolves with the player's value again) and the new ones'. */
    for( int pass = 0; pass < 2; pass++ )
    {
        const struct VarPManagerPreview* list = pass == 0 ? old : mgr->preview;
        int const n = pass == 0 ? old_count : count;
        for( int i = 0; i < n; i++ )
        {
            int const varp = preview_base_varp(mgr, &list[i]);
            int seen = 0;
            if( varp < 0 )
                continue;
            for( int j = 0; j < announced_count; j++ )
                seen |= announced[j] == varp;
            if( seen )
                continue;
            announced[announced_count++] = varp;
            notify_change(mgr, varp);
        }
    }
    return announced_count;
}

bool
VarPManager_TransformDependsOnVarp(
    const struct VarPManager* mgr,
    const int* transforms,
    int transform_count,
    int transform_varbit,
    int transform_varp,
    int varp_id)
{
    assert(mgr);

    /* No table is no dependency: the record has no transform at all, which is
     * a different thing from one whose key is missing. */
    if( transform_count <= 0 )
        return false;
    assert(transforms);

    if( transform_varp == varp_id )
        return true;

    /* The indirect key. A varbit is a field packed inside some varp, and the
     * wire carries that BASE varp -- so a table keyed on a varbit depends on a
     * varp it names nowhere. Dropping this is a door that never opens while
     * every packet involved arrives correctly. */
    if( transform_varbit >= 0 && transform_varbit < mgr->varbit_count )
    {
        struct VarBitType const* varbit = &mgr->varbit_types[transform_varbit];

        if( varbit->basevar == varp_id )
            return true;
    }

    return false;
}

/* --- session checkpoint (replay/replay_checkpoint.h) --------------------- */

#include "replay/replay_checkpoint_util.h"

struct VarPManager*
VarPManager_CheckpointTake(struct VarPManager const* mgr)
{
    struct VarPManager* cp;
    struct ToriMem_Group* g = ToriMem_Session();

    assert(mgr);
    cp = ToriMem_Calloc(g, 1, sizeof(*cp));
    assert(cp);
    /* The values only: the type tables are the cache's, loaded once per
     * session (RS_BootState_ConfigReady on App::boot), and the callbacks are the App's. */
    cp->varp_count = mgr->varp_count;
    cp->var = Ckpt_Dup(g, mgr->var, (size_t)mgr->varp_count * sizeof(int));
    cp->var_serv = Ckpt_Dup(g, mgr->var_serv, (size_t)mgr->varp_count * sizeof(int));
    cp->var_long_count = mgr->var_long_count;
    cp->var_long = Ckpt_Dup(g, mgr->var_long, (size_t)mgr->var_long_count * sizeof(int64_t));
    cp->var_long_serv = Ckpt_Dup(g, mgr->var_long_serv, (size_t)mgr->var_long_count * sizeof(int64_t));
    cp->var_long_set = Ckpt_Dup(g, mgr->var_long_set, (size_t)mgr->var_long_count);
    return cp;
}

void
VarPManager_CheckpointRestore(
    struct VarPManager* mgr,
    struct VarPManager const* cp)
{
    struct ToriMem_Group* g = ToriMem_Session();
    struct VarPManager old;
    int n;

    assert(mgr);
    assert(cp);
    old = *mgr;
    mgr->varp_count = cp->varp_count;
    mgr->var = Ckpt_Dup(g, cp->var, (size_t)cp->varp_count * sizeof(int));
    mgr->var_serv = Ckpt_Dup(g, cp->var_serv, (size_t)cp->varp_count * sizeof(int));
    mgr->var_long_count = cp->var_long_count;
    mgr->var_long = Ckpt_Dup(g, cp->var_long, (size_t)cp->var_long_count * sizeof(int64_t));
    mgr->var_long_serv = Ckpt_Dup(g, cp->var_long_serv, (size_t)cp->var_long_count * sizeof(int64_t));
    mgr->var_long_set = Ckpt_Dup(g, cp->var_long_set, (size_t)cp->var_long_count);
    /* A debug preview overlay belongs to the moment it was posed. */
    mgr->preview_count = 0;

    /* Every value that moved reaches the change callback, as a packet's write
     * does (VarPManager_ApplySync): loc and npc transforms re-resolve from it.
     * After all of them are in, so a callback reading another varp reads the
     * restored one. Not the server-update callback: what the transmit hooks
     * made of these values is restored with the CS2 host and the tree. */
    n = old.varp_count > mgr->varp_count ? old.varp_count : mgr->varp_count;
    for( int i = 0; i < n; i++ )
    {
        int const was = i < old.varp_count ? old.var[i] : 0;
        int const now = i < mgr->varp_count ? mgr->var[i] : 0;

        /* The map is the session's (installed once), so a slot names the
         * same id in the checkpoint as now. */
        if( was != now && i < mgr->varp_count )
            notify_change(mgr, VarPManager_IdAtSlot(mgr, i));
    }
    n = old.var_long_count > mgr->var_long_count ? old.var_long_count : mgr->var_long_count;
    for( int i = 0; i < n; i++ )
    {
        int64_t const was = i < old.var_long_count && old.var_long_set[i] ? old.var_long[i] : 0;
        int64_t const now = i < mgr->var_long_count && mgr->var_long_set[i] ? mgr->var_long[i] : 0;

        if( was != now && i < mgr->varp_count )
            notify_change(mgr, VarPManager_IdAtSlot(mgr, i));
    }
    ToriMem_Free(g, old.var);
    ToriMem_Free(g, old.var_serv);
    ToriMem_Free(g, old.var_long);
    ToriMem_Free(g, old.var_long_serv);
    ToriMem_Free(g, old.var_long_set);
}

void
VarPManager_CheckpointFree(struct VarPManager* cp)
{
    struct ToriMem_Group* g = ToriMem_Session();

    if( !cp )
        return;
    ToriMem_Free(g, cp->var);
    ToriMem_Free(g, cp->var_serv);
    ToriMem_Free(g, cp->var_long);
    ToriMem_Free(g, cp->var_long_serv);
    ToriMem_Free(g, cp->var_long_set);
    ToriMem_Free(g, cp);
}

size_t
VarPManager_CheckpointBytes(struct VarPManager const* cp)
{
    assert(cp);
    return sizeof(*cp) + (size_t)cp->varp_count * 2u * sizeof(int) +
           (size_t)cp->var_long_count * (2u * sizeof(int64_t) + 1u);
}

int
VarPManager_CheckpointEqual(
    struct VarPManager const* a,
    struct VarPManager const* b,
    char* why,
    int why_cap)
{
    assert(a);
    assert(b);
    CKPT_EQ_INT(a, b, varp_count, why, why_cap);
    for( int i = 0; i < a->varp_count; i++ )
    {
        if( a->var[i] != b->var[i] )
        {
            Ckpt_Why(why, why_cap, "var[%d] %d != %d", i, a->var[i], b->var[i]);
            return 0;
        }
        if( a->var_serv[i] != b->var_serv[i] )
        {
            Ckpt_Why(why, why_cap, "var_serv[%d] %d != %d", i, a->var_serv[i], b->var_serv[i]);
            return 0;
        }
    }
    CKPT_EQ_INT(a, b, var_long_count, why, why_cap);
    for( int i = 0; i < a->var_long_count; i++ )
    {
        if( a->var_long_set[i] != b->var_long_set[i] || a->var_long[i] != b->var_long[i] ||
            a->var_long_serv[i] != b->var_long_serv[i] )
        {
            Ckpt_Why(why, why_cap, "var_long[%d] %lld != %lld", i, (long long)a->var_long[i],
                     (long long)b->var_long[i]);
            return 0;
        }
    }
    return 1;
}
