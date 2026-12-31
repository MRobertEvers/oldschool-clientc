#ifndef WORLD_MOVER_TEXT_H
#define WORLD_MOVER_TEXT_H

/*
 * The text the movers carry, out of the mover records (moverstore,
 * docs: the 64 MB LostCity 289 dense-stores design, section 4).
 *
 * A player or npc record holds a 16-bit handle where it used to hold the
 * bytes: a player's name and its three name decorations, an actor's overhead
 * chat while it shows, an npc's name and five option labels. The record is
 * read every frame and the text only by the event that needs it (a menu row,
 * an overhead line), so the bytes live here:
 *
 *   - Short strings, owned by one record: a slot of 32, 64 or 128 bytes,
 *     whichever holds it, from that size's free list. The record gives it
 *     back when it changes or goes (MoverText_Put replaces, MoverText_Drop
 *     ends). An overhead chat holds its slot only while it shows.
 *   - Npc labels (a name and five options), shared: interned by content, one
 *     entry per distinct set some npc shows NOW, never per npc. Counted: every
 *     holder (a live npc, a removal's snapshot) took a reference with
 *     MoverText_InternLabels and gives it back with MoverText_ReleaseLabels;
 *     the last release frees the entry, and its handle is the next one out.
 *     An npc renamed every tick holds one entry, not one per name it had.
 *
 * Handle 0 is "none" for both: MoverText_Get answers "", MoverText_Labels an
 * empty set. Nothing here is read per frame by a walk: every access is one
 * index.
 */

#include "entity_facets.h"
#include "entity_pool.h"

#include <stdint.h>

#define MOVER_TEXT_NONE 0

/** An npc's name and options, as the type (or the server's override) states
 *  them. The same shape as a loc's labels (WorldEntity_SceneryInfo). */
struct WorldMoverLabels
{
    /* 64, matching ToriRS_Npctype.name (TORIRS_NAME_MAX) -- col-tagged names
     * like "<col=00ffff>Ancestral Glyph</col>" don't fit in 32. */
    char name[64];
    struct WorldEntityFacet_Action actions[5];
};

struct MoverTextClass
{
    unsigned char** pages;
    int page_count;
    /** Slots handed out so far (the high-water); a freed slot goes on the
     *  free list and is the next one out. */
    int used;
    int free_head; /* slot index + 1, 0 = none */
    int live;
};

#define MOVER_TEXT_CLASSES 3

/** One interned label set and its holders, a record of MoverText.labels. */
struct MoverTextLabelEntry
{
    struct WorldMoverLabels labels;
    uint32_t hash;
    /** Holders: live npcs and queued removal snapshots. */
    int refs;
};

struct MoverText
{
    struct MoverTextClass classes[MOVER_TEXT_CLASSES];
    /** The label sets some holder shows now (struct MoverTextLabelEntry; a
     *  handle is its index + 1). An intrusive pool: a set's last release
     *  puts its record on the free list, the next set interned takes it
     *  before the pool grows, and the lookup walks the use list. Records do
     *  not move (pages), so a MoverText_Labels pointer is good while held.
     *  Made by the first intern. */
    struct World_EntityPool labels;
};

/** Replace the string `old` names with `s` (NULL or "" -> none): `old` is
 *  given back, the new handle returned. `s` is kept to its first `max_len`
 *  bytes (at most MOVER_TEXT_MAX), as the fixed field it replaces cut it. */
uint16_t
MoverText_Put(
    struct MoverText* text,
    uint16_t old,
    char const* s,
    int max_len);

#define MOVER_TEXT_MAX 127

/** Give a string back; MOVER_TEXT_NONE is accepted. */
void
MoverText_Drop(
    struct MoverText* text,
    uint16_t handle);

/** The string, "" for MOVER_TEXT_NONE. Valid until the handle is dropped or
 *  replaced. */
char const*
MoverText_Get(
    struct MoverText const* text,
    uint16_t handle);

/** The handle of a label set equal to `probe`, interning it on first sight,
 *  with one reference taken for the caller (MoverText_ReleaseLabels gives it
 *  back). */
uint16_t
MoverText_InternLabels(
    struct MoverText* text,
    struct WorldMoverLabels const* probe);

/** Give back one reference to label set `handle`; the last frees it.
 *  MOVER_TEXT_NONE (the empty set nobody holds) is accepted. */
void
MoverText_ReleaseLabels(
    struct MoverText* text,
    uint16_t handle);

/** The label set, an empty one for MOVER_TEXT_NONE. */
struct WorldMoverLabels const*
MoverText_Labels(
    struct MoverText const* text,
    uint16_t handle);

/** Strings live now, every size together (tests, the memory summary). */
int
MoverText_LiveCount(struct MoverText const* text);

/** Label sets held now (tests, the memory summary). */
int
MoverText_LabelsHeld(struct MoverText const* text);

/** Free everything; the store is empty and usable afterwards. NULL is
 *  accepted. */
void
MoverText_Free(struct MoverText* text);

#endif
