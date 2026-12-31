/**
 * `//` comment lines in a square's .jm2 and .jl2 (editor_types.h
 * Editor_SquareNote): the editor reads what cachepack reads (a line that is
 * `//` after leading spaces, anywhere, is skipped: cp_decode.c map_read) and
 * writes every one of them back where it stood.
 *
 *   open -> save is byte-identical for a commented square (header, between
 *   tiles, under the banner, at the end, indented, inside a foreign section);
 *   a comment above a tile that an edit clears stays above the next line;
 *   a comment above a loc that an edit deletes moves to the end, not away;
 *   a real torirs_extras square (a provenance header) opens and keeps it.
 *
 * argv: [content-dir]   (the real-square check runs when it has the square)
 */

#include "editor/editor_doc.h"
#include "editor/editor_jm2.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_checks;
static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    g_checks++;
    if( !condition )
    {
        fprintf(stderr, "FAIL: %s\n", what);
        g_failures++;
    }
}

static char*
emit_jm2(const struct Editor_Square* square)
{
    size_t const size = Editor_Jm2Emit(square, NULL, 0);
    char* text = malloc(size + 1);
    if( !text )
        abort();
    Editor_Jm2Emit(square, text, size + 1);
    return text;
}

static char*
emit_jl2(const struct Editor_Square* square)
{
    size_t const size = Editor_Jl2Emit(square, NULL, 0);
    char* text = malloc(size + 1);
    if( !text )
        abort();
    Editor_Jl2Emit(square, text, size + 1);
    return text;
}

static const char k_jm2[] = "// RS727 m16_101; profile-decoded and widened for OSRS239.\n"
                            "// a second header line\n"
                            "==== MAP ====\n"
                            "// above trailing\n"
                            "trailing=00ff\n"
                            "0 0 1: h11 u48\n"
                            "  // indented, between two tiles\n"
                            "0 0 2: h24 u48\n"
                            "// above the last tile\n"
                            "1 5 5: f2\n"
                            "// at the end\n"
                            "\n"
                            "==== SERVER ====\n"
                            "// a foreign section's comment\n"
                            "x=1\n";

static const char k_jl2[] = "// RS727 l16_101; all ids rewritten through the import ledger.\n"
                            "==== LOC ====\n"
                            "0 42 0: 7 10 1\n"
                            "// Keep the hand-rock scenery on level 0, but render the two\n"
                            "// foreclaws on the presentation level.\n"
                            "1 39 35: 8 10\n"
                            "0 22 19: 9 10\n"
                            "// at the end\n";

static void
test_round_trip(void)
{
    struct Editor_Doc* doc = calloc(1, sizeof(*doc));
    struct Editor_Square* square;
    char* text;

    if( !doc )
        abort();
    Editor_DocInit(doc, NULL);
    square = Editor_DocOpenSquare(doc, 16, 101);
    check(Editor_Jm2Parse(square, k_jm2, strlen(k_jm2)).status == EDITOR_PARSE_OK, "jm2: a commented square parses");
    check(Editor_Jl2Parse(square, k_jl2, strlen(k_jl2)).status == EDITOR_PARSE_OK, "jl2: a commented square parses");
    check(square->loc_count == 3, "jl2: the comments are not locs");
    check(square->tiles[Editor_TileIndex(0, 2, 0)].height == 24, "jm2: the tile under an indented comment is read");

    text = emit_jm2(square);
    check(strcmp(text, k_jm2) == 0, "jm2: open -> save is byte-identical with every comment where it stood");
    if( strcmp(text, k_jm2) != 0 )
        fprintf(stderr, "--- emitted ---\n%s--- end ---\n", text);
    free(text);
    text = emit_jl2(square);
    check(strcmp(text, k_jl2) == 0, "jl2: open -> save is byte-identical with every comment where it stood");
    if( strcmp(text, k_jl2) != 0 )
        fprintf(stderr, "--- emitted ---\n%s--- end ---\n", text);
    free(text);

    /* Clear the tile the indented comment stood above: it stays above the
     * next line written. */
    memset(&square->tiles[Editor_TileIndex(0, 2, 0)], 0, sizeof(struct Editor_Tile));
    text = emit_jm2(square);
    check(strstr(text, "0 0 1: h11 u48\n  // indented, between two tiles\n// above the last tile\n1 5 5: f2\n") != NULL,
        "jm2: a cleared tile's comment stays, above the next line");
    free(text);

    /* Delete the loc the foreclaws comment stood above: it moves to the end. */
    Editor_SquareLocRemoveAt(square, 1);
    text = emit_jl2(square);
    check(strstr(text, "0 22 19: 9 10\n// Keep the hand-rock scenery") != NULL && strstr(text, "// at the end\n") != NULL,
        "jl2: a deleted loc's comment moves to the end, not away");
    check(strncmp(text, "// RS727 l16_101", 16) == 0, "jl2: the header stays first");
    free(text);

    /* A re-parse is a reload: no comment doubles. */
    check(Editor_Jm2Parse(square, k_jm2, strlen(k_jm2)).status == EDITOR_PARSE_OK
              && Editor_Jm2Parse(square, k_jm2, strlen(k_jm2)).status == EDITOR_PARSE_OK,
        "jm2: parsing twice");
    text = emit_jm2(square);
    check(strcmp(text, k_jm2) == 0, "jm2: parsing twice keeps one copy of each comment");
    free(text);

    /* Not a comment: a tile line with a trailing `//` is refused, as cachepack refuses it. */
    {
        static const char bad[] = "==== MAP ====\n0 0 1: h11 // no\n";
        check(Editor_Jm2Parse(square, bad, strlen(bad)).status != EDITOR_PARSE_OK,
            "jm2: a trailing // on a tile line is refused (cachepack refuses it too)");
    }
    Editor_DocFree(doc);
    free(doc);
}

static char*
slurp(
    const char* root,
    const char* rel,
    size_t* out_size)
{
    char path[1400];
    FILE* f;
    long size;
    char* data;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    f = fopen(path, "rb");
    if( !f )
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    rewind(f);
    data = malloc((size_t)size + 1);
    if( !data || fread(data, 1, (size_t)size, f) != (size_t)size )
        abort();
    fclose(f);
    data[size] = '\0';
    *out_size = (size_t)size;
    return data;
}

static void
test_real_square(const char* content)
{
    size_t size = 0;
    char* jm2 = slurp(content, "maps/torirs_extras/m16_101.jm2", &size);
    struct Editor_Doc* doc;
    struct Editor_Square* square;
    char* text;

    if( !jm2 )
    {
        printf("editor_jm2_notes_test: no maps/torirs_extras/m16_101.jm2 under %s: the real square is not checked\n",
            content);
        return;
    }
    doc = calloc(1, sizeof(*doc));
    if( !doc )
        abort();
    Editor_DocInit(doc, NULL);
    square = Editor_DocOpenSquare(doc, 16, 101);
    check(Editor_Jm2Parse(square, jm2, size).status == EDITOR_PARSE_OK, "real: torirs_extras m16_101.jm2 parses");
    text = emit_jm2(square);
    check(strcmp(text, jm2) == 0, "real: torirs_extras m16_101.jm2 saves byte-identical, its header kept");
    free(text);
    free(jm2);
    Editor_DocFree(doc);
    free(doc);
}

int
main(
    int argc,
    char** argv)
{
    test_round_trip();
    if( argc > 1 )
        test_real_square(argv[1]);
    printf("editor_jm2_notes_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
