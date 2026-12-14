/**
 * A file the editor makes joins the open revconfig's list, in the same save
 * (the owner's ruling "Revconfigs spell out EVERY FILE ALWAYS"; editor_host.h,
 * Editor_HostListFor / Editor_HostListTextEdit).
 *
 *   editor_lists_test <scratch-dir>
 *
 * First the list edit on its own (sorted place, a header kept on top, no
 * second line for a listed file, a removed copy's note going with it), then
 * through the real local host on a small tree written under <scratch-dir>:
 * a new script and a new spawn file are named by the world's lists, a save of
 * a file that exists changes no list, a removal takes the line out, a world's
 * copy of an official script takes the official file's line (with the
 * official file's hash on a note) and gives it back when it goes, and the
 * revision's list and another world's are never written.
 */

#include "editor/editor_alloc.h"
#include "editor/editor_doc.h"
#include "editor/editor_host.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#ifdef _WIN32
#include <direct.h>
#define lists_mkdir(p) _mkdir(p)
#else
#define lists_mkdir(p) mkdir((p), 0755)
#endif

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

static void
mkdir_p(const char* path)
{
    char buf[1300];

    snprintf(buf, sizeof(buf), "%s", path);
    for( char* p = buf + 1; *p; p++ )
    {
        if( *p == '/' )
        {
            *p = '\0';
            lists_mkdir(buf);
            *p = '/';
        }
    }
    lists_mkdir(buf);
}

static void
put(
    const char* root,
    const char* rel,
    const char* text)
{
    char path[1300];
    char dir[1300];
    char* slash;
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    snprintf(dir, sizeof(dir), "%s", path);
    slash = strrchr(dir, '/');
    assert(slash);
    *slash = '\0';
    mkdir_p(dir);
    f = fopen(path, "wb");
    assert(f);
    fputs(text, f);
    fclose(f);
}

/* The file's text ("" when absent), in a static buffer. */
static const char*
slurp(
    const char* root,
    const char* rel)
{
    static char text[8192];
    char path[1300];
    FILE* f;
    size_t n;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    f = fopen(path, "rb");
    if( !f )
        return "";
    n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    return text;
}

static int
edit_is(
    const char* text,
    const char* add,
    const char* note,
    const char* remove,
    const char* want)
{
    char* out = NULL;
    size_t length = 0;
    int changed = Editor_HostListTextEdit(text, strlen(text), add, note, remove, &out, &length);
    int ok;

    if( !want )
        return !changed && !out;
    ok = changed && out && length == strlen(want) && memcmp(out, want, length) == 0;
    if( !ok )
        fprintf(stderr, "  got: [%.*s]\n  want: [%s]\n", (int)length, out ? out : "", want);
    ToriMem_Free(ToriMem_Editor(), out);
    return ok;
}

static void
test_text_edit(void)
{
    const char* list = "// header\n// two\na/a.rs2\nb/b.rs2\nd/d.rs2\n";

    check(Editor_HostListFor("server/scripts/w/f/x.rs2") && strcmp(Editor_HostListFor("server/scripts/w/f/x.rs2"),
                                                                   "script.packsources") == 0,
          "a script is the scripts list's");
    check(Editor_HostListFor("server/scripts/w/c.constant") &&
              strcmp(Editor_HostListFor("server/scripts/w/c.constant"), "script.packsources") == 0,
          "a constant file is in the script list");
    check(Editor_HostListFor("server/scripts/w/t.dbtable") &&
              strcmp(Editor_HostListFor("server/scripts/w/t.dbtable"), "dbtable.packsources") == 0 &&
              Editor_HostListFor("configs/w/v.varp") &&
              strcmp(Editor_HostListFor("configs/w/v.varp"), "varp.packsources") == 0,
          "a dbtable file and a varp file are in their record lists");
    check(Editor_HostListFor("server/scripts/w/areas/edited/configs/m50_50.spawn")
              && strcmp(Editor_HostListFor("server/scripts/w/areas/edited/configs/m50_50.spawn"), "spawn.packsources") == 0,
          "a spawn file is the spawns list's");
    check(!Editor_HostListFor("maps/w/m50_50.jm2") && !Editor_HostListFor("server/scripts/w/notes.txt"),
          "a square and a text note are in no list of these");

    check(edit_is(list, "c/c.rs2", NULL, NULL, "// header\n// two\na/a.rs2\nb/b.rs2\nc/c.rs2\nd/d.rs2\n"),
          "a line goes in its sorted place");
    check(edit_is(list, "0/0.rs2", NULL, NULL, "// header\n// two\n0/0.rs2\na/a.rs2\nb/b.rs2\nd/d.rs2\n"),
          "a first line goes under the header, not above it");
    check(edit_is("// h\na.rs2", "z.rs2", NULL, NULL, "// h\na.rs2\nz.rs2\n"),
          "a last line after a list with no final newline starts its own line");
    check(edit_is(list, "b/b.rs2", NULL, NULL, NULL), "a listed file is not listed twice");
    check(edit_is(list, NULL, NULL, "b/b.rs2", "// header\n// two\na/a.rs2\nd/d.rs2\n"), "a line comes out");
    check(edit_is(list, NULL, NULL, "x/x.rs2", NULL), "removing a line the list has not changes nothing");
    check(edit_is(list, "c/c.rs2", "// official-hash 0123 of b/b.rs2", "b/b.rs2",
                  "// header\n// two\na/a.rs2\n// official-hash 0123 of b/b.rs2\nc/c.rs2\nd/d.rs2\n"),
          "a copy takes the official line's place, its note above it");
    check(edit_is("// h\na.rs2\n// official-hash 1 of o.rs2\nc.rs2\nd.rs2\n", NULL, NULL, "c.rs2", "// h\na.rs2\nd.rs2\n"),
          "a removed copy's note goes with it");
    check(edit_is("// h\na.rs2\n// official-hash 1 of o.rs2\nc.rs2\n", "b.rs2", NULL, NULL,
                  "// h\na.rs2\nb.rs2\n// official-hash 1 of o.rs2\nc.rs2\n"),
          "a line put before a noted line goes above its note");
}

static void
test_host(const char* scratch)
{
    char root[1100];
    struct EditorHost host;
    char rev[64];
    const char* text;

    snprintf(root, sizeof(root), "%s/tree", scratch);
    put(root, "meta.ini", "[cache]\nrev_name = rev\n");
    put(root, "pack/rev/script.packsources", "// rev\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\n");
    put(root, "pack/wld/script.packsources", "// wld\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\n"
                                          "server/scripts/wld/f/f.rs2\n");
    put(root, "pack/wld/spawn.packsources", "// wld\nserver/scripts/rev/z/m50_50.spawn\n");
    put(root, "pack/other/script.packsources", "// other\nserver/scripts/rev/a/a.rs2\n");
    put(root, "server/scripts/rev/a/a.rs2", "[proc,a]\n");
    put(root, "server/scripts/rev/b/b.rs2", "[proc,b]\n");
    put(root, "server/scripts/rev/z/m50_50.spawn", "");
    put(root, "server/scripts/wld/f/f.rs2", "[proc,f]\n");

    check(Editor_HostTreeRevision(root, rev, sizeof(rev)) && strcmp(rev, "rev") == 0, "the tree's revision is rev");
    Editor_AllocSetPackRevconfig("pack_revconfig_wld.ini");
    Editor_HostOpenLocal(&host, root, NULL);
    check(host.vtable->session(host.user_data, 1) == EDITOR_HOST_OK, "the session lock can be taken");

    /* A new script: one line, in its place. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/g/g.rs2", 0, "[proc,g]\n", 9)
              == EDITOR_HOST_OK,
          "a new script saves");
    check(strcmp(slurp(root, "pack/wld/script.packsources"),
                 "// wld\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\nserver/scripts/wld/f/f.rs2\n"
                 "server/scripts/wld/g/g.rs2\n") == 0,
          "the open revconfig's list names the new script");
    check(strcmp(slurp(root, "pack/other/script.packsources"), "// other\nserver/scripts/rev/a/a.rs2\n") == 0
              && strstr(slurp(root, "pack/rev/script.packsources"), "wld/g") == NULL,
          "no other revconfig's list changes");

    /* A save of a file that exists changes no list. */
    put(root, "pack/wld/script.packsources", "// wld\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\n"
                                          "server/scripts/wld/f/f.rs2\nserver/scripts/wld/g/g.rs2\n");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/f/f.rs2", 0, "[proc,f2]\n", 10)
              == EDITOR_HOST_OK,
          "an existing script saves");
    check(strstr(slurp(root, "pack/wld/script.packsources"), "wld/f/f.rs2\nserver/scripts/wld/g/g.rs2\n") != NULL,
          "a save of a listed file leaves the list as it was");

    /* The world's copy of an official script takes its line. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/replaces/b/b.rs2", 0, "[proc,b]\n", 9)
              == EDITOR_HOST_OK,
          "a world's copy of an official script saves");
    text = slurp(root, "pack/wld/script.packsources");
    check(strstr(text, "server/scripts/rev/b/b.rs2\n") == NULL, "the copy's list no longer names the official file");
    check(strstr(text, "// official-hash ") != NULL
              && strstr(text, " of server/scripts/rev/b/b.rs2 when the copy was made\n"
                              "server/scripts/wld/replaces/b/b.rs2\n") != NULL,
          "the copy is named under a note holding the official file's hash");
    check(strstr(slurp(root, "pack/rev/script.packsources"), "server/scripts/rev/b/b.rs2\n") != NULL,
          "the revision still builds its own file");

    /* Removing the copy gives the official line back, note and all gone. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/replaces/b/b.rs2", 0, NULL, 0)
              == EDITOR_HOST_OK,
          "the copy is removed");
    check(strcmp(slurp(root, "pack/wld/script.packsources"),
                 "// wld\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\nserver/scripts/wld/f/f.rs2\n"
                 "server/scripts/wld/g/g.rs2\n") == 0,
          "the official file is named again and the copy's line and note are gone");

    /* A removed script leaves the list. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/g/g.rs2", 0, NULL, 0) == EDITOR_HOST_OK,
          "a script is removed");
    check(strstr(slurp(root, "pack/wld/script.packsources"), "wld/g/g.rs2") == NULL, "its line is gone");

    /* A square's first edited spawn file joins the spawns list; its removal
     * takes it out. */
    check(host.vtable->spawn_save(host.user_data, 50, 50, "npc=man 3200 3200 0\n", 20) == EDITOR_HOST_OK,
          "a square's edited spawns save");
    check(strcmp(slurp(root, "pack/wld/spawn.packsources"),
                 "// wld\nserver/scripts/rev/z/m50_50.spawn\nserver/scripts/wld/areas/edited/configs/m50_50.spawn\n")
              == 0,
          "the spawns list names the new spawn file");
    check(host.vtable->spawn_save(host.user_data, 50, 50, NULL, 0) == EDITOR_HOST_OK, "the spawn file is removed");
    check(strcmp(slurp(root, "pack/wld/spawn.packsources"), "// wld\nserver/scripts/rev/z/m50_50.spawn\n") == 0,
          "its line is gone");

    host.vtable->session(host.user_data, 0);
    host.vtable->free_(host.user_data);
}

int
main(
    int argc,
    char** argv)
{
    if( argc < 2 )
    {
        fprintf(stderr, "usage: %s <scratch-dir>\n", argv[0]);
        return 2;
    }
    test_text_edit();
    test_host(argv[1]);
    printf("editor_lists_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
