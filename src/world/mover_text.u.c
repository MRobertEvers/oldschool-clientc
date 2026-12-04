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

uint16_t
MoverText_InternLabels(
    struct MoverText* text,
    struct WorldMoverLabels const* probe)
{
    uint32_t hash;
    struct WorldMoverLabels* entry;

    assert(text);
    assert(probe);
    hash = mover_text_labels_hash(probe);
    /* One entry per npc type a session has met: a few hundred, compared by
     * hash, at an npc's add or retype -- never per frame. */
    for( int i = 0; i < text->label_count; i++ )
    {
        if( text->label_hashes[i] == hash && mover_text_labels_equal(text->labels[i], probe) )
            return (uint16_t)(i + 1);
    }
    if( text->label_count == text->label_cap )
    {
        int const cap = text->label_cap ? text->label_cap * 2 : 64;
        struct WorldMoverLabels** labels =
            ToriMem_Realloc(ToriMem_Scene(), text->labels, (size_t)cap * sizeof(*labels));
        uint32_t* hashes =
            ToriMem_Realloc(ToriMem_Scene(), text->label_hashes, (size_t)cap * sizeof(*hashes));
        assert(labels);
        assert(hashes);
        text->labels = labels;
        text->label_hashes = hashes;
        text->label_cap = cap;
    }
    assert(text->label_count < 0xFFFF);
    entry = ToriMem_Alloc(ToriMem_Scene(), sizeof(*entry));
    assert(entry);
    memcpy(entry, probe, sizeof(*entry));
    text->labels[text->label_count] = entry;
    text->label_hashes[text->label_count] = hash;
    text->label_count++;
    return (uint16_t)text->label_count;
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
    assert(handle <= text->label_count);
    return text->labels[handle - 1];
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
    for( int i = 0; i < text->label_count; i++ )
        ToriMem_Free(ToriMem_Scene(), text->labels[i]);
    ToriMem_Free(ToriMem_Scene(), text->labels);
    ToriMem_Free(ToriMem_Scene(), text->label_hashes);
    memset(text, 0, sizeof(*text));
}
