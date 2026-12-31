#ifndef V4_WORLD_ENTITY_MODELS_H
#define V4_WORLD_ENTITY_MODELS_H

/*
 * How each entity looks: by its EntityId, the ids that it has in Scene. A part of World, which
 * knows no more of them than the numbers. An entity without a row is not drawn.
 *
 * THE OLD LOOK STAYS UNTIL THE NEW ONE IS THERE. Whoever changes a look says which asset is wanted
 * (EntityModels_RequestModel), and goes on. When an asset is filled, all who wait for it show it
 * from then on (EntityModels_ShowLoaded). What is not needed any more is handed back
 * (EntityModels_TakeUnused).
 */
#include <stdbool.h>
#include <stdint.h>

enum EntityModelKind
{
    ENTITY_MODEL_NONE,
    ENTITY_MODEL_LOC,
    ENTITY_MODEL_ITEM,
    ENTITY_MODEL_PLAYER,
    ENTITY_MODEL_NPC,
    ENTITY_MODEL_PROJECTILE,
    ENTITY_MODEL_SPOTANIM,
    ENTITY_MODEL_ARROW /* round the boat that he steers */
};

struct EntityModel
{
    int entity; /* 0: a free row */
    /* From 1 on, and used again: what the grid says of it, for v3's painter takes no number as
     * large as an EntityId becomes. */
    int number;
    /* A loc's and an arrow's alone, which stand still: World's pool of this kind, its place there,
     * and the map that it stands on (a boat's deck, or 0). Of all others the Painter says it, for
     * each picture (painter/world_painter.h). */
    enum EntityModelKind kind;
    int pool_index;
    int view;
    int half; /* a loc: which of two it is (PlacedLoc) */
    /* Locked assets. */
    int requested_asset; /* 0: nothing is to be seen of it */
    int shown_asset;     /* 0: nothing yet */
    /* The one that is drawn: its own copy of what is shown, posed (a thing of a moving group). 0:
     * none yet. */
    int instance;
    /* Of what is shown, for the Painter: how high it is, and how far it reaches from its middle. */
    int height;
    int radius;
    /* A loc's, and an arrow's: it stands still, so this is known when it is placed. Fine units from
     * the world's corner; the sequence that it plays (-1: none), and since which cycle. */
    int x;
    int y;
    int z;
    int yaw;
    int sequence;
    uint64_t sequence_start;
    bool replaced;             /* a loc: another one gave way to it then */
    bool sequence_from_packet; /* a loc: a packet said the sequence, not its type */
    bool is_waiting;           /* it is in Looks::waiting */
};

struct EntityModels
{
    struct EntityModel* rows; /* by EntityId, open addressed */
    int row_count;            /* a power of two, or 0 */
    int used;
    int* entities; /* by number; of a free one: the next free one, less than 0, or 0 */
    int number_count;
    int free_number; /* 0: none */
    int* waiting;    /* entities whose wanted asset is not filled yet; some of them gone since */
    int waiting_count;
    int waiting_capacity;
    struct EntityModelUnused
    {
        int id;
        bool is_instance; /* to be removed; else an asset, to be unlocked */
    }* unused;
    int unused_count;
    int unused_capacity;
};

/* All that was handed out goes, without EntityModels_TakeUnused. NULL is not fine: it is a field of
 * World's. */
void
EntityModels_Free(struct EntityModels* l);
/* The entity's model. Valid until the next request or removal. NULL: it has none. */
struct EntityModel*
EntityModels_FindModel(
    struct EntityModels const* l,
    int entity);
/* The model with this number, which has to exist (EntityModel::number). */
struct EntityModel*
EntityModels_FindByNumber(
    struct EntityModels const* l,
    int number);
/* The entity is to show this asset once it is loaded; 0: nothing. Takes the caller's lock on the
 * asset. If it is loaded already, call EntityModels_ShowLoaded. */
void
EntityModels_RequestModel(
    struct EntityModels* l,
    int entity,
    int asset);
/* This asset was loaded: every entity that waited for it shows it from now on. */
void
EntityModels_ShowLoaded(
    struct EntityModels* l,
    int asset,
    int height,
    int reach);
/* Entity `to` takes the place of `from`, and shows the model of `from` until its own is loaded. */
void
EntityModels_MoveToEntity(
    struct EntityModels* l,
    int from,
    int to);
/* The entity was removed. Does nothing if it had no model. */
void
EntityModels_RemoveModel(
    struct EntityModels* l,
    int entity);

/* The next asset to unlock or instance to remove. False: none. */
bool
EntityModels_TakeUnused(
    struct EntityModels* l,
    struct EntityModelUnused* out);

#endif
