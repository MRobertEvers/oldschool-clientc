#ifndef RSCACHE_DATATYPES_DAT1_CONFIG_COMPONENT_H
#define RSCACHE_DATATYPES_DAT1_CONFIG_COMPONENT_H

#include <stdbool.h>
#include <stdint.h>

/* A record variant (src/forms/misc/component_jag_forms.h). */
struct RSCache_Dat1ComponentForm;

// Interface widgets from the dat1 INTERFACES jagfile (single file "data").
// See Client-TS Component.unpack / v0 dat1a_config_component.

enum RSCache_Dat1ComponentType
{
    RSCACHE_DAT1_COMPONENT_TYPE_LAYER = 0,
    RSCACHE_DAT1_COMPONENT_TYPE_UNUSED = 1,
    RSCACHE_DAT1_COMPONENT_TYPE_INV = 2,
    RSCACHE_DAT1_COMPONENT_TYPE_RECT = 3,
    RSCACHE_DAT1_COMPONENT_TYPE_TEXT = 4,
    RSCACHE_DAT1_COMPONENT_TYPE_GRAPHIC = 5,
    RSCACHE_DAT1_COMPONENT_TYPE_MODEL = 6,
    RSCACHE_DAT1_COMPONENT_TYPE_INV_TEXT = 7,
    RSCACHE_DAT1_COMPONENT_TYPE_LINE = 9,
};

enum RSCache_Dat1ComponentButtonType
{
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_OK = 1,
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TARGET = 2,
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CLOSE = 3,
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_TOGGLE = 4,
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_SELECT = 5,
    RSCACHE_DAT1_COMPONENT_BUTTON_TYPE_CONTINUE = 6,
};

struct RSCache_Dat1ConfigComponent
{
    int id;
    int layer;
    int type;
    int buttonType;
    int clientCode;
    int width;
    int height;
    int x;
    int y;
    int** scripts;
    int scripts_count;
    int* scripts_lengths;
    int alpha;
    int overlayer;
    int* scriptComparator;
    int* scriptOperand;
    /** Sized independently of scripts_count in the cache format. */
    int comparator_count;
    int* invSlotObjId;
    int* invSlotObjCount;
    int seqFrame;
    int seqCycle;
    int* children;
    int children_count;
    int activeModelType;
    int activeModel;
    int anim;
    int activeAnim;
    int zoom;
    int xan;
    int yan;
    int scroll;
    bool hide;
    char* targetVerb;
    char* targetText;
    int targetMask;
    char* option;
    int marginX;
    int marginY;
    int colour;
    int activeColour;
    int overColour;
    int activeOverColour;
    int modelType;
    int model;
    char* text;
    char* activeText;
    bool draggable;
    bool interactable;
    bool usable;
    bool swappable;
    bool fill;
    bool center;
    bool shadowed;
    int* invSlotOffsetX;
    int* invSlotOffsetY;
    // Sprite name refs into the media jagfile (e.g. "miscgraphics,2").
    char* graphic;
    char* activeGraphic;
    char** invSlotGraphic;
    char** iop;
    int* childX;
    int* childY;
    // Title-font slot 0-3 (p11/p12/b12/q8), not an archive id.
    int font;
};

#define RSCACHE_DAT1_COMPONENT_INV_SLOTS 20
#define RSCACHE_DAT1_COMPONENT_IOPS 5
/** Where the first record starts: after the archive's g2 component count. */
#define RSCACHE_DAT1_COMPONENT_FIRST_RECORD 2

/** A string inside an encoded record: `len` bytes at `p`, NOT terminated.
 *  `p` NULL: the record has no such string. */
struct RSCache_Dat1ComponentStr
{
    const char* p;
    int len;
};

/**
 * One component read in place (RSCache_Dat1ComponentViewRead): every scalar
 * decoded, every variable-length part a pointer into the encoded bytes. It
 * allocates nothing -- fill it on the stack -- and is valid while the bytes
 * it was read from are. Field names and defaults are the heap record's.
 *
 * Strings that the heap record holds as "" when present and empty (graphic,
 * text, target verb and text, option) have `p` set and `len` 0; the ones it
 * holds as NULL when empty (an inventory slot's graphic, an item op) have `p`
 * NULL. An empty option of an OK / TOGGLE / SELECT / CONTINUE button is the
 * button's own word ("Ok", "Select", "Continue"), as the heap record's is.
 */
/** The most inventory slots (width x height) a dat1 component may state; a
 *  view that states more is damaged (RSCache_Dat1ComponentViewRead: -1). */
#define RSCACHE_DAT1_COMPONENT_INV_MAX_CELLS 65536

struct RSCache_Dat1ComponentView
{
    int id;
    int layer;
    int type;
    int buttonType;
    int clientCode;
    int width;
    int height;
    int alpha;
    int overlayer;
    /** comparator_count entries of 3 bytes: g1 comparator, g2 operand
     *  (RSCache_Dat1ComponentViewComparator). */
    int comparator_count;
    const uint8_t* comparators;
    /** scripts_count scripts, each a g2 length then that many g2 opcodes
     *  (RSCache_Dat1ComponentViewScript). */
    int scripts_count;
    const uint8_t* scripts;
    int scroll;
    bool hide;
    /** children_count entries of 6 bytes: g2 id, g2s_12 x, g2s_12 y
     *  (RSCache_Dat1ComponentViewChild). */
    int children_count;
    const uint8_t* children;
    bool draggable;
    bool interactable;
    bool usable;
    bool swappable;
    int marginX;
    int marginY;
    /** An INV's slot offsets and graphics. */
    bool has_inv_slots;
    int16_t invSlotOffsetX[RSCACHE_DAT1_COMPONENT_INV_SLOTS];
    int16_t invSlotOffsetY[RSCACHE_DAT1_COMPONENT_INV_SLOTS];
    struct RSCache_Dat1ComponentStr invSlotGraphic[RSCACHE_DAT1_COMPONENT_INV_SLOTS];
    /** An INV's or INV_TEXT's item ops. */
    bool has_iop;
    struct RSCache_Dat1ComponentStr iop[RSCACHE_DAT1_COMPONENT_IOPS];
    bool fill;
    bool center;
    bool shadowed;
    int font;
    int colour;
    int activeColour;
    int overColour;
    int activeOverColour;
    struct RSCache_Dat1ComponentStr text;
    struct RSCache_Dat1ComponentStr activeText;
    struct RSCache_Dat1ComponentStr graphic;
    struct RSCache_Dat1ComponentStr activeGraphic;
    int modelType;
    int model;
    int activeModelType;
    int activeModel;
    int anim;
    int activeAnim;
    int zoom;
    int xan;
    int yan;
    struct RSCache_Dat1ComponentStr targetVerb;
    struct RSCache_Dat1ComponentStr targetText;
    int targetMask;
    struct RSCache_Dat1ComponentStr option;
};

/** A view with the heap record's defaults (RSCache_Dat1ConfigComponentInit). */
void
RSCache_Dat1ComponentViewInit(struct RSCache_Dat1ComponentView* view);

/**
 * Read the record body at `body` (just past its id preamble) in the record
 * variant `form` (component_jag_v1 / component_jag_v2;
 * RSCache_Dat1ConfigComponentForm names a profile's), as component `id` of
 * interface `layer`. Returns where the record ends, or -1 for a record that
 * runs past `size` (a damaged archive; `out` is then not to be used).
 */
int
RSCache_Dat1ComponentViewRead(
    struct RSCache_Dat1ComponentView* out,
    const void* data,
    int size,
    int body,
    int id,
    int layer,
    const struct RSCache_Dat1ComponentForm* form);

/**
 * Step over the record at *pos_inout (start it at
 * RSCACHE_DAT1_COMPONENT_FIRST_RECORD and *layer_inout at -1): its id, the
 * sticky layer its 65535 preamble sets, and where its body starts. false at
 * the end of the data, or at a record that runs past it: then *pos_inout is
 * -1 (a damaged archive).
 */
bool
RSCache_Dat1ComponentNext(
    const void* data,
    int size,
    const struct RSCache_Dat1ComponentForm* form,
    int* pos_inout,
    int* layer_inout,
    int* id_out,
    int* body_out);

/** Script `index`'s opcodes (big-endian g2 each) and their count. */
const uint8_t*
RSCache_Dat1ComponentViewScript(
    const struct RSCache_Dat1ComponentView* view,
    int index,
    int* length_out);

static inline void
RSCache_Dat1ComponentViewChild(
    const struct RSCache_Dat1ComponentView* view,
    int index,
    int* id_out,
    int* x_out,
    int* y_out)
{
    const uint8_t* at = view->children + 6 * index;
    *id_out = (at[0] << 8) | at[1];
    *x_out = (int16_t)((at[2] << 8) | at[3]);
    *y_out = (int16_t)((at[4] << 8) | at[5]);
}

static inline void
RSCache_Dat1ComponentViewComparator(
    const struct RSCache_Dat1ComponentView* view,
    int index,
    int* comparator_out,
    int* operand_out)
{
    const uint8_t* at = view->comparators + 3 * index;
    *comparator_out = at[0];
    *operand_out = (at[1] << 8) | at[2];
}

// components[] is indexed by component id; entries may be NULL (filtered or gaps).
struct RSCache_Dat1ConfigComponentList
{
    struct RSCache_Dat1ConfigComponent** components;
    int components_count;
    /* A decoded list is packed once its decode ends: every component in
     * `packed` (one array) and every array and string they own in
     * `packed_block` (one block), instead of a struct plus a dozen small
     * blocks each -- ~40,000 allocations for LostCity 289's interfaces, each
     * with its own headers. `components` points into `packed`. Both NULL for
     * a list that was not packed; RSCache_Dat1ConfigComponentListFree frees
     * whichever it is. A packed component's arrays are the list's: it is never
     * freed on its own. */
    struct RSCache_Dat1ConfigComponent* packed;
    void* packed_block;
};

/** NULL for a damaged archive: a record that runs past its end. */
struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecode(
    void* data,
    int size);

/**
 * Decode only components whose id is flagged in needed[]; LAYER children of kept
 * components are flagged as encountered (ids referenced before their definition in
 * the stream would be missed — pass a pre-seeded needed[] for full subtrees).
 */
struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeFiltered(
    void* data,
    int size,
    bool* needed,
    int needed_count);

/**
 * The list in the record variant `form`: component_jag_v1 is the 225 client's
 * record (no alpha, one-byte child count, no `swappable`, two colours after a
 * rect's or text's colour), component_jag_v2 the 245.2 / 254 / 289 clients'
 * -- the one RSCache_Dat1ConfigComponentListNewDecode reads.
 */
struct RSCache_Dat1ConfigComponentList*
RSCache_Dat1ConfigComponentListNewDecodeForm(
    void* data,
    int size,
    const struct RSCache_Dat1ComponentForm* form);

struct RSCache;

/** The component record variant the profile's revision table names
 *  (misc.component_jag): component_jag_v1 for lc225, component_jag_v2 for
 *  every other. A profile with no revision table is refused
 *  (RSCache_ProfileRev). */
const struct RSCache_Dat1ComponentForm*
RSCache_Dat1ConfigComponentForm(const struct RSCache* cache);

int
RSCache_Dat1ConfigComponentListPeekCount(
    void* data,
    int size);

/**
 * Bring a zeroed allocation to this type's defaults.
 *
 * Eight fields are -1, and every one of them has a real zero: component 0 and
 * layer 0 exist, `type` 0 is LAYER, `buttonType` 0 is "not a button" only by
 * accident of it never being written, `anim`/`activeAnim` 0 is sequence 0, and
 * `targetMask` 0 is a valid mask. Zero-initialising would make every component
 * claim to be layer 0's child.
 */
void
RSCache_Dat1ConfigComponentInit(struct RSCache_Dat1ConfigComponent* component);

/**
 * Decode one component — its id preamble and body — reporting bytes consumed.
 *
 * **Not an opcode stream.** A component is a fixed header followed by sections
 * chosen by `type` and `buttonType`, so there is no per-opcode split to make and
 * no terminator: the record ends where its last conditional section ends. That
 * is why this type takes the registry's whole-record `decode` override rather
 * than `decode_op`.
 *
 * One consequence of decoding a record in isolation: the `65535` preamble that
 * sets the *layer* is sticky across a stream, so a record decoded on its own
 * reports the layer only if it carries the preamble itself. Walk the archive
 * with `RSCache_Dat1ConfigComponentListNewDecode` when the layer matters.
 */
int
RSCache_Dat1ConfigComponentDecodeInplace(
    struct RSCache_Dat1ConfigComponent* component,
    const void* data,
    int size);

/** Release what the record owns, leaving the struct itself to the caller. */
void
RSCache_Dat1ConfigComponentFreeInplace(struct RSCache_Dat1ConfigComponent* component);

void
RSCache_Dat1ConfigComponentFree(struct RSCache_Dat1ConfigComponent* component);

void
RSCache_Dat1ConfigComponentListFree(struct RSCache_Dat1ConfigComponentList* list);

#endif
