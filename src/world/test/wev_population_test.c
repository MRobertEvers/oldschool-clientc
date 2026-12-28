#include "features/features.h"
#include "mem/torirs_mem.h"
#include "engine/world_builder/world_paint.h"
#include "world/world.h"
#include "painters/painters.h"
#include "toridraw_types.h"
#include "engine/world_builder/scenery_element.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int borrowed_calls;
static void borrowed(void* user,struct WorldPaint* p)
{(void)user;++borrowed_calls;painter_add_normal_scenery(p->painter,6,6,0,905,1,1,0);}
static int at(struct PaintersBuffer* b,int id)
{for(int i=0;i<b->command_count;++i)if(b->commands[i]._bf_kind==PNTR_CMD_ELEMENT &&
  painter_command_element_id(&b->commands[i])==id)return i;return -1;}
static int g_failures;
/* One condition per check, so a failure names what was missing. */
#define CHECK(cond) do{ if(!(cond)){ printf("FAIL %s:%d: %s\n",__FILE__,__LINE__,#cond); g_failures++; } }while(0)
static int has(struct PaintersBuffer* b,int id)
{for(int i=0;i<b->command_count;++i)if(b->commands[i]._bf_kind==PNTR_CMD_ELEMENT &&
  painter_command_element_id(&b->commands[i])==id)return 1;return 0;}
int main(void)
{
    ToriDraw_InitSinTable();ToriDraw_InitCosTable();
    struct World* world=World_New();World_ResetScene(world,50,50,16);World_SetLoadComplete(world,true);
    struct WorldPaint* paint=WorldPaint_New(world,NULL);WorldPaint_Reset(paint);
    struct WorldEntityFacet_IdleAnimations idle={0};
    World_PlayerSpawn(world,901,0,3,3,idle);
    World_NpcSpawn(world,902,123,0,4,4,1,idle);
    World_SpotanimSpawn(world,903,0,5,5,0,0,0,30);
    char actions[5][32]={{0}};
    World_SceneryRegister(world, SceneryElement_Slot(904), 904,4321,7,7,0,1,1,10,0,0,"Mast",(const char(*)[32])actions,1);
    struct WorldEntity_Scenery* loc=SceneryElement_Get(world,904);assert(loc);
    /* A runtime LOC_ADD_CHANGE spawn, flagged as the builder flags one
     * (world_scenery.u.c): the entry AND the world's count, which the cycle
     * reads before it walks the pool for them. */
    loc->runtime_spawn=true;world->runtime_spawn_count++;loc->painter_wall_ab=-1;
    paint->foreign_actor_register_fn=borrowed;
    struct PaintersBuffer b={.commands=ToriMem_Calloc(ToriMem_Render(),128,sizeof(*b.commands)),.command_capacity=128};
    painter_set_draw_distance(paint->painter,16);
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(has(&b,901)); CHECK(has(&b,902)); CHECK(has(&b,903)); CHECK(has(&b,904)); CHECK(has(&b,905));
    CHECK(borrowed_calls==1);
    paint->suppress_dynamic_population=true;
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(!has(&b,901)); CHECK(!has(&b,902)); CHECK(!has(&b,903)); CHECK(!has(&b,905));
    CHECK(has(&b,904)); /* runtime scenery stays live */
    CHECK(borrowed_calls==1);
    paint->suppress_dynamic_population=false;
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(has(&b,901)); CHECK(has(&b,902)); CHECK(has(&b,903)); CHECK(has(&b,904)); CHECK(has(&b,905));
    CHECK(borrowed_calls==2);
    /* A deck's graphic draws on the deck's own plane; in the root world only the
     * player's plane does, and a rev-239 shot on its own. */
    World_SpotanimSpawn(world,906,1,8,8,0,0,0,30);
    World_ProjectileSpawn(world,907,1,0,9*128,9*128,10*128,9*128,0,0,0,0,30,0,0,0,0);
    World_SetFeatures(world,ToriRS_Features_OSRS());
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(has(&b,906)); CHECK(has(&b,907));
    paint->foreign_actor_register_fn=NULL;
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(!has(&b,906)); CHECK(has(&b,907));
    World_SetFeatures(world,NULL);
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(!has(&b,907));
    /* A graphic with an element of its own is drawn right over its actor, from
     * every side, a big npc's as a one-tile one's; without one nothing is. */
    int const big=World_NpcSpawn(world,910,124,0,8,8,5,idle);
    World_NpcSetSpotanim(world,big,0,77,0,0,false);
    WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,0,0,0);
    CHECK(has(&b,910)); CHECK(!has(&b,911));
    struct WorldEntity_NPC* bn=World_EntityPoolGet(&world->entities.npc,big);
    bn->spotanims.items[0].element_id=911;
    int const eyes[4][2]={{1,1},{15,1},{1,15},{15,15}};
    for(int e=0;e<4;e++){
        WorldPaint_RegisterDynamics(paint);painter_paint_bucket(paint->painter,&b,eyes[e][0],eyes[e][1],0);
        CHECK(has(&b,910)); CHECK(has(&b,911)); CHECK(at(&b,911)>at(&b,910));
    }
    ToriMem_Free(ToriMem_Render(),b.commands);WorldPaint_Free(paint);World_Free(world);
    if(g_failures){ printf("wev_population_test: %d failure(s)\n",g_failures); return 1; }
    puts("flat view population: own/borrowed actors and graphics removed; runtime scenery retained; next-frame restoration PASS");
    return 0;
}
