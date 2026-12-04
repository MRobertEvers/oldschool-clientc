/* Compiled into world.c (#include "mover_text.u.c"): every build of the
 * World has it, with no list of its own to keep. */
#include "mover_text.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* Slot sizes, and slots per page: a page is one ordinary block of 1, 2 or
 * 4 KB. A handle is (class + 1) << 14 | slot. */
static int const k_slot_bytes[MOVER_TEXT_CLASSES] = { 32, 64, 128 };
#define MOVER_TEXT_PAGE_SHIFT 5
#define MOVER_TEXT_PAGE_SLOTS (1 << MOVER_TEXT_PAGE_SHIFT)
#define MOVER_TEXT_SLOT_BITS 14
#define MOVER_TEXT_SLOT_MAX (1 << MOVER_TEXT_SLOT_BITS)

static unsigned char*
mover_text_slot_at(
    struct MoverTextClass const* cls,
    int c,
    int slot)
{
    assert(slot >= 0);
    assert(slot < cls->used);
    return cls->pages[slot >> MOVER_TEXT_PAGE_SHIFT] +
           (size_t)(slot & (MOVER_TEXT_PAGE_SLOTS - 1)) * (size_t)k_slot_bytes[c];
}

static int
mover_text_slot_take(
    struct MoverTextClass* cls,
    int c)
{
    int slot;

    if( cls->free_head > 0 )
    {
        slot = cls->free_head - 1;
        memcpy(&cls->free_head, mover_text_slot_at(cls, c, slot), sizeof(cls->free_head));
    }
    else
    {
        slot = cls->used;
        assert(slot < MOVER_TEXT_SLOT_MAX);
        if( (slot >> MOVER_TEXT_PAGE_SHIFT) >= cls->page_count )
        {
            unsigned char** pages = ToriMem_Realloc(
                ToriMem_Scene(), cls->pages, (size_t)(cls->page_count + 1) * sizeof(*pages));
            assert(pages);
            pages[cls->page_count] =
                ToriMem_Alloc(ToriMem_Scene(), (size_t)MOVER_TEXT_PAGE_SLOTS * (size_t)k_slot_bytes[c]);
            assert(pages[cls->page_count]);
            cls->pages = pages;
            cls->page_count++;
        }
        cls->used++;
    }
    cls->live++;
    return slot;
}

void
MoverText_Drop(
    struct MoverText* text,
    uint16_t handle)
{
    struct MoverTextClass* cls;
    int c;
    int slot;

    assert(text);
    if( handle == MOVER_TEXT_NONE )
        return;
    c = (handle >> MOVER_TEXT_SLOT_BITS) - 1;
    slot = handle & (MOVER_TEXT_SLOT_MAX - 1);
    assert(c >= 0);
    assert(c < MOVER_TEXT_CLASSES);
    cls = &text->classes[c];
    memcpy(mover_text_slot_at(cls, c, slot), &cls->free_head, sizeof(cls->free_head));
    cls->free_head = slot + 1;
    assert(cls->live > 0);
    cls->live--;
}

uint16_t
MoverText_Put(
    struct MoverText* text,
    uint16_t old,
    char const* s,
    int max_len)
{
    size_t len;
    int c;
    int slot;
    unsigned char* bytes;

    assert(text);
    assert(max_len > 0);
    assert(max_len <= MOVER_TEXT_MAX);
    MoverText_Drop(text, old);
    /* null-sentinel: NULL, like "", clears the text */
    if( !s || s[0] == '\0' )
        return MOVER_TEXT_NONE;
    len = strlen(s);
    if( len > (size_t)max_len )
        len = (size_t)max_len;
    for( c = 0; c < MOVER_TEXT_CLASSES - 1 && len + 1 > (size_t)k_slot_bytes[c]; c++ )
        ;
    slot = mover_text_slot_take(&text->classes[c], c);
    bytes = mover_text_slot_at(&text->classes[c], c, slot);
    memcpy(bytes, s, len);
    bytes[len] = '\0';
    return (uint16_t)(((c + 1) << MOVER_TEXT_SLOT_BITS) | slot);
}

char const*
MoverText_Get(
    struct MoverText const* text,
    uint16_t handle)
{
    int c;

    assert(text);
    if( handle == MOVER_TEXT_NONE )
        return "";
    c = (handle >> MOVER_TEXT_SLOT_BITS) - 1;
    assert(c >= 0);
    assert(c < MOVER_TEXT_CLASSES);
    return (char const*)mover_text_slot_at(&text->classes[c], c, handle & (MOVER_TEXT_SLOT_MAX - 1));
}

static uint32_t
mover_text_labels_hash(struct WorldMoverLabels const* labels)
{
    /* FNV-1a over the strings and codes: the bytes past a NUL are not part
     * of the value. */
    uint32_t h = 2166136261u;
    for( char const* p = labels->name; *p; p++ )
        h = (h ^ (uint8_t)*p) * 16777619u;
    for( int i = 0; i < 5; i++ )
    {
        h = (h ^ 0xffu) * 16777619u;
        h = (h ^ labels->actions[i].code) * 16777619u;
        for( char const* p = labels->actions[i].name; *p; p++ )
            h = (h ^ (uint8_t)*p) * 16777619u;
    }
    return h;
}

static int
mover_text_labels_equal(
    struct WorldMoverLabels const* a,
    struct WorldMoverLabels const* b)
{
    if( strcmp(a->name, b->name) != 0 )
        return 0;
    for( int i = 0; i < 5; i++ )
    {
        if( a->actions[i].code != b->actions[i].code )
            return 0;
        if( strcmp(a->actions[i].name, b->actions[i].name) != 0 )
            return 0;
    }
    return 1;
}

/* Label entries per page: one ordinary block of about 2 KB. */
#define MOVER_TEXT_LABEL_PAGE_SHIFT 3

uint16_t
MoverText_InternLabels(
    struct MoverText* text,
    struct WorldMoverLabels const* probe)
{
    struct World_EntityPool* pool;
    struct MoverTextLabelEntry* entry;
    uint32_t hash;
    int at;

    assert(text);
    assert(probe);
    pool = &text->labels;
    if( pool->element_size == 0 )
        World_EntityPoolInitSmall(pool, (int)sizeof(struct MoverTextLabelEntry), MOVER_TEXT_LABEL_PAGE_SHIFT);
    hash = mover_text_labels_hash(probe);
    /* One record per label set an npc shows now: a few dozen, compared by
     * hash, at an npc's add, retype or rename -- never per frame. */
    for( at = World_EntityPoolHead(pool); at != WORLD_ENTITY_NIL; at = World_EntityPoolNext(pool, at) )
    {
        entry = World_EntityPoolAt(pool, at);
        if( entry->hash == hash && mover_text_labels_equal(&entry->labels, probe) )
        {
            entry->refs++;
            return (uint16_t)(at + 1);
        }
    }
    /* A record the last holder gave back, before the pool grows. */
    at = World_EntityPoolAlloc(pool);
    assert(at >= 0);
    /* A uint16 handle, 0 taken by "none". */
    assert(at < 0xFFFF);
    entry = World_EntityPoolAt(pool, at);
    memcpy(&entry->labels, probe, sizeof(entry->labels));
    entry->hash = hash;
    entry->refs = 1;
    return (uint16_t)(at + 1);
}

void
MoverText_ReleaseLabels(
    struct MoverText* text,
    uint16_t handle)
{
    struct MoverTextLabelEntry* entry;

    assert(text);
    if( handle == MOVER_TEXT_NONE )
        return;
    assert(World_EntityPoolIsActive(&text->labels, handle - 1));
    entry = World_EntityPoolAt(&text->labels, handle - 1);
    assert(entry->refs > 0);
    if( --entry->refs > 0 )
        return;
    World_EntityPoolRelease(&text->labels, handle - 1);
}

struct WorldMoverLabels const*
MoverText_Labels(
    struct MoverText const* text,
    uint16_t handle)
{
    static struct WorldMoverLabels const k_empty;

    assert(text);
    if( handle == MOVER_TEXT_NONE )
        return &k_empty;
    /* A released set has no reader: its handle was given back. */
    assert(World_EntityPoolIsActive(&text->labels, handle - 1));
    return &((struct MoverTextLabelEntry const*)World_EntityPoolAt(&text->labels, handle - 1))->labels;
}

int
MoverText_LabelsHeld(struct MoverText const* text)
{
    assert(text);
    return text->labels.active_count;
}

int
MoverText_LiveCount(struct MoverText const* text)
{
    int live = 0;

    assert(text);
    for( int c = 0; c < MOVER_TEXT_CLASSES; c++ )
        live += text->classes[c].live;
    return live;
}

void
MoverText_Free(struct MoverText* text)
{
    if( !text )
        return;
    for( int c = 0; c < MOVER_TEXT_CLASSES; c++ )
    {
        for( int i = 0; i < text->classes[c].page_count; i++ )
            ToriMem_Free(ToriMem_Scene(), text->classes[c].pages[i]);
        ToriMem_Free(ToriMem_Scene(), text->classes[c].pages);
    }
    World_EntityPoolFree(&text->labels);
    memset(text, 0, sizeof(*text));
}
