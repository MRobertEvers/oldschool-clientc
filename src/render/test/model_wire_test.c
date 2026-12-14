/*
 * A model through the wire (toridraw_wire.c) with the optional parts of its
 * cold block absent: no merged normals, no vertex bones, no face bones.
 *
 * Each optional part is a presence flag and then, only when present, its
 * bytes. The world rebuild's worker writes every placed model this way and
 * the game thread reads it back (TaskWorker_Threaded_WorldRebuild_Run). On
 * 2026-12-04 the writer's "absent: stop after the flag" became an assert; in a
 * release build that wrote junk after a 0 flag, the reader fell out of step,
 * and every web client crashed on its first worker rebuild (Out of bounds
 * memory access while the new scene staged). What follows the model on the
 * wire must therefore read back exactly where the writer put it.
 *
 * Run: make -C src test-model-wire
 */

#include "toridraw_model.h"
#include "toridraw_wire.h"

#include <stdio.h>
#include <stdlib.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

enum
{
    VERTICES = 4,
    AFTER = 0x5EED1234,
};

/* `model`, then AFTER: the bytes, and the model read back. */
static struct ToriDraw_Model*
round_trip(
    struct ToriDraw_Model const* model,
    int* after,
    int* consumed_all)
{
    struct ToriDraw_WireOut out;
    struct ToriDraw_WireIn in;
    struct ToriDraw_Model* back;
    void* bytes;
    size_t size;

    ToriDraw_WireOutCount(&out);
    ToriDraw_WireModelPut(&out, model);
    ToriDraw_WirePutI32(&out, AFTER);
    size = out.at;
    bytes = malloc(size);
    if( !bytes )
        abort();
    ToriDraw_WireOutInto(&out, bytes, size);
    ToriDraw_WireModelPut(&out, model);
    ToriDraw_WirePutI32(&out, AFTER);

    ToriDraw_WireIn(&in, bytes, size);
    back = ToriDraw_WireModelGet(&in);
    *after = ToriDraw_WireGetI32(&in);
    *consumed_all = in.at == in.size;
    free(bytes);
    return back;
}

int
main(void)
{
    ToriDraw_PrepareStatics();

    /* Normals but nothing else optional: the shape of most placed locs. */
    {
        struct ToriDraw_Model* model = ToriDraw_ModelNew(VERTICES, 0, 0);
        struct ToriDraw_ModelCold* cold = ToriDraw_ModelColdWrite(model);
        struct ToriDraw_Model* back;
        struct ToriDraw_ModelCold const* back_cold;
        int after = 0;
        int consumed_all = 0;

        cold->normals = ToriDraw_NormalsNew(VERTICES, 0);
        cold->normals->vertex_normals_count = VERTICES;
        for( int i = 0; i < VERTICES; i++ )
            cold->normals->vertex_normals[i].x = 100 + i;

        back = round_trip(model, &after, &consumed_all);
        back_cold = ToriDraw_ModelColdRead(back);
        TEST_ASSERT(after == AFTER, "what follows the model reads back where it was written");
        TEST_ASSERT(consumed_all, "the reader ends where the writer ended");
        TEST_ASSERT(back->vertex_count == VERTICES, "the model's counts");
        TEST_ASSERT(back_cold->normals != NULL, "its normals");
        TEST_ASSERT(back_cold->normals && back_cold->normals->vertex_normals_count == VERTICES,
            "every vertex normal");
        TEST_ASSERT(back_cold->normals && back_cold->normals->vertex_normals[3].x == 103,
            "the normals' values");
        TEST_ASSERT(back_cold->merged_normals == NULL, "no merged normals stays none");
        TEST_ASSERT(back_cold->vertex_bones == NULL, "no vertex bones stays none");
        TEST_ASSERT(back_cold->face_bones == NULL, "no face bones stays none");
        ToriDraw_ModelFree(back);
        ToriDraw_ModelFree(model);
    }

    /* A cold block with none of the optional parts (only a placement). */
    {
        struct ToriDraw_Model* model = ToriDraw_ModelNew(VERTICES, 0, 0);
        struct ToriDraw_ModelCold* cold = ToriDraw_ModelColdWrite(model);
        struct ToriDraw_Model* back;
        int after = 0;
        int consumed_all = 0;

        cold->post_transform = true;
        cold->post_orient = 2;
        back = round_trip(model, &after, &consumed_all);
        TEST_ASSERT(after == AFTER, "an empty cold block: what follows reads back");
        TEST_ASSERT(consumed_all, "an empty cold block: the reader ends where the writer ended");
        TEST_ASSERT(ToriDraw_ModelColdRead(back)->post_orient == 2, "the placement");
        TEST_ASSERT(ToriDraw_ModelColdRead(back)->normals == NULL, "no normals stays none");
        ToriDraw_ModelFree(back);
        ToriDraw_ModelFree(model);
    }

    ToriDraw_NormalsPoolDrain();
    if( g_failures )
    {
        printf("model_wire_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("model_wire_test: ok\n");
    return 0;
}
