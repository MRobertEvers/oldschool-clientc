/**
 * A file the editor makes joins the open revconfig's list, in the same save
 * (the owner's ruling "Revconfigs spell out EVERY FILE ALWAYS"; editor_host.h,
 * Editor_HostListFor / Editor_HostListTextEdit).
 *
 *   editor_lists_test <scratch-dir>
 *
 * First the list edit on its own (sorted place, a header kept on top, no
 * second line for a listed file, a removed version's note going with it),
 * then through the real local host on a small tree written under
 * <scratch-dir>: a new script and a new spawn file are named by the world's
 * lists, a save of a file that exists changes no list, a removal takes the
 * line out, a file the host was told is the world's version of another
 * (Editor_HostLocalVersionOf) takes that file's line under the version note
 * and gives it back when it goes, a new file at another's relative path that
 * nobody said is a version is only a new file, and the revision's list and
 * another world's are never written; last the lists check, which also
 * refuses a list line or a folder under the old replaces/.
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

/* Whether the file is absent. */
static int
slurp_missing(
    const char* root,
    const char* rel)
{
    char path[1300];
    FILE* f;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    f = fopen(path, "rb");
    if( !f )
        return 1;
    fclose(f);
    return 0;
}

static void
remove_rel(
    const char* root,
    const char* rel)
{
    char path[1300];

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    remove(path);
}

static int
edit_in(
    int ordered,
    const char* text,
    const char* add,
    const char* note,
    const char* remove,
    const char* want)
{
    char* out = NULL;
    size_t length = 0;
    int changed = Editor_HostListTextEdit(text, strlen(text), add, note, remove, ordered, &out, &length);
    int ok;

    if( !want )
        return !changed && !out;
    ok = changed && out && length == strlen(want) && memcmp(out, want, length) == 0;
    if( !ok )
        fprintf(stderr, "  got: [%.*s]\n  want: [%s]\n", (int)length, out ? out : "", want);
    ToriMem_Free(ToriMem_Editor(), out);
    return ok;
}

static int
edit_is(
    const char* text,
    const char* add,
    const char* note,
    const char* remove,
    const char* want)
{
    return edit_in(0, text, add, note, remove, want);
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
    /* spawn.packsources: its order is the load order, never re-sorted */
    check(edit_in(1, "// h\nz.spawn\nb.spawn\n", "a.spawn", NULL, NULL, "// h\nz.spawn\nb.spawn\na.spawn\n"),
          "ordered: a new line goes after the last, the list is not sorted");
    check(edit_in(1, "// h\nz.spawn\nb.spawn\ny.spawn\n", "c.spawn", "// version of b.spawn hash 1", "b.spawn",
                  "// h\nz.spawn\n// version of b.spawn hash 1\nc.spawn\ny.spawn\n"),
          "ordered: a version takes its original's place, its note above it");
    check(edit_in(1, "// h\nz.spawn\n// version of b.spawn hash 1\nc.spawn\ny.spawn\n", "b.spawn", NULL, "c.spawn",
                  "// h\nz.spawn\nb.spawn\ny.spawn\n"),
          "ordered: the original comes back in the removed copy's place");
    check(edit_in(1, "// h\nz.spawn\nb.spawn\n", NULL, NULL, "z.spawn", "// h\nb.spawn\n"),
          "ordered: a line comes out, the rest keep their order");
    check(edit_is(list, "0/0.rs2", NULL, NULL, "// header\n// two\n0/0.rs2\na/a.rs2\nb/b.rs2\nd/d.rs2\n"),
          "a first line goes under the header, not above it");
    check(edit_is("// h\na.rs2", "z.rs2", NULL, NULL, "// h\na.rs2\nz.rs2\n"),
          "a last line after a list with no final newline starts its own line");
    check(edit_is(list, "b/b.rs2", NULL, NULL, NULL), "a listed file is not listed twice");
    check(edit_is(list, NULL, NULL, "b/b.rs2", "// header\n// two\na/a.rs2\nd/d.rs2\n"), "a line comes out");
    check(edit_is(list, NULL, NULL, "x/x.rs2", NULL), "removing a line the list has not changes nothing");
    check(edit_is(list, "c/c.rs2", "// version of b/b.rs2 hash 0123", "b/b.rs2",
                  "// header\n// two\na/a.rs2\n// version of b/b.rs2 hash 0123\nc/c.rs2\nd/d.rs2\n"),
          "a version takes the other file's line's place, its note above it");
    check(edit_is("// h\na.rs2\n// version of o.rs2 hash 1\nc.rs2\nd.rs2\n", NULL, NULL, "c.rs2", "// h\na.rs2\nd.rs2\n"),
          "a removed version's note goes with it");
    check(edit_is("// h\na.rs2\n// version of o.rs2 hash 1\nc.rs2\n", "b.rs2", NULL, NULL,
                  "// h\na.rs2\nb.rs2\n// version of o.rs2 hash 1\nc.rs2\n"),
          "a line put before a noted line goes above its note");
}

static void
test_host(const char* scratch)
{
    char root[1100];
    struct EditorHost host;
    char rev[64];
    const char* text;
    char kept[4096];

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

    /* A new file at the revision file's relative path that nobody said is a
     * version of it is a new file: both lines. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/a/a.rs2", 0, "[proc,a2]\n", 10)
              == EDITOR_HOST_OK,
          "a new script at the revision file's relative path saves");
    text = slurp(root, "pack/wld/script.packsources");
    check(strstr(text, "server/scripts/rev/a/a.rs2\n") != NULL && strstr(text, "server/scripts/wld/a/a.rs2\n") != NULL
              && strstr(text, "// version of") == NULL,
          "no path makes it a version: the list names it beside the revision's file, with no note");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/a/a.rs2", 0, NULL, 0) == EDITOR_HOST_OK
              && strstr(slurp(root, "pack/wld/script.packsources"), "wld/a/a.rs2") == NULL
              && strstr(slurp(root, "pack/wld/script.packsources"), "server/scripts/rev/a/a.rs2\n") != NULL,
          "its removal takes only its own line out");

    /* The world's version of a revision script (Make copy's plan told the
     * host) takes the revision file's line, under the version note. */
    Editor_HostLocalVersionOf(&host, "server/scripts/wld/b/b.rs2", "server/scripts/rev/b/b.rs2");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/b/b.rs2", 0, "[proc,b]\n", 9)
              == EDITOR_HOST_OK,
          "a world's version of a revision script saves");
    text = slurp(root, "pack/wld/script.packsources");
    check(strstr(text, "server/scripts/rev/b/b.rs2\n") == NULL, "the world's list no longer names the revision's file");
    {
        const char* note = strstr(text, "// version of server/scripts/rev/b/b.rs2 hash ");
        const char* end = note ? strchr(note, '\n') : NULL;

        check(note && end && end - note == (long)strlen("// version of server/scripts/rev/b/b.rs2 hash 0123456789abcdef")
                  && strncmp(end + 1, "server/scripts/wld/b/b.rs2\n", 27) == 0,
              "the version is named under a note holding the revision file's hash");
    }
    check(strstr(text, "replaces") == NULL, "no replaces/ anywhere");
    snprintf(kept, sizeof(kept), "%s", text);
    check(strstr(slurp(root, "pack/rev/script.packsources"), "server/scripts/rev/b/b.rs2\n") != NULL,
          "the revision still builds its own file");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/b/b.rs2", 0, "[proc,b2]\n", 10)
              == EDITOR_HOST_OK
              && strcmp(slurp(root, "pack/wld/script.packsources"), kept) == 0,
          "what the host was told is used once: a second save changes no list");

    /* Removing the version gives the revision file's line back, note and
     * all gone: the note says which file. */
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_TEXT, "rs2:wld/b/b.rs2", 0, NULL, 0)
              == EDITOR_HOST_OK,
          "the version is removed");
    check(strcmp(slurp(root, "pack/wld/script.packsources"),
                 "// wld\nserver/scripts/rev/a/a.rs2\nserver/scripts/rev/b/b.rs2\nserver/scripts/wld/f/f.rs2\n"
                 "server/scripts/wld/g/g.rs2\n") == 0,
          "the revision's file is named again and the version's line and note are gone");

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

    /* A record file a save makes (Copy to new, a server overlay, a cache
     * record's world copy) joins its type's list in the same save; the
     * removal of its last record takes the file and the line away. Until
     * 2026-12-14 a record save made the file and no line, and every build
     * after it stopped. */
    put(root, "pack/wld/npc.packsources", "// wld\nconfigs/rev/all.npc\n");
    put(root, "configs/rev/all.npc", "[man]\nname=Man\n");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_CFG, "npc:copy@world:wld/copy.npc", 0, "[copy]\nname=Copy\n",
              strlen("[copy]\nname=Copy\n"))
              == EDITOR_HOST_OK,
          "a new record saves into a new world file");
    check(strcmp(slurp(root, "pack/wld/npc.packsources"), "// wld\nconfigs/rev/all.npc\nconfigs/wld/copy.npc\n") == 0,
          "the world's npc.packsources names the new record file");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_CFG, "npc:copy@wld/copy/configs/copy.npc", 0,
              "[copy]\nwanderrange=2\n", strlen("[copy]\nwanderrange=2\n"))
              == EDITOR_HOST_OK,
          "its server overlay saves into a new file of the world's server folder");
    check(strcmp(slurp(root, "pack/wld/npc.packsources"),
                 "// wld\nconfigs/rev/all.npc\nconfigs/wld/copy.npc\nserver/scripts/wld/copy/configs/copy.npc\n") == 0,
          "and that file joins the list too, in its sorted place");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_CFG, "npc:second@world:wld/copy.npc", 0,
              "[second]\nname=Second\n", strlen("[second]\nname=Second\n"))
              == EDITOR_HOST_OK
              && strstr(slurp(root, "configs/wld/copy.npc"), "[second]") != NULL,
          "a second record in that file");
    check(strcmp(slurp(root, "pack/wld/npc.packsources"),
                 "// wld\nconfigs/rev/all.npc\nconfigs/wld/copy.npc\nserver/scripts/wld/copy/configs/copy.npc\n") == 0,
          "a save into a file that exists changes no list");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_CFG, "npc:copy@world:wld/copy.npc", 0, NULL, 0)
              == EDITOR_HOST_OK
              && strstr(slurp(root, "configs/wld/copy.npc"), "[second]") != NULL,
          "one of two records removed: the file stays");
    check(host.vtable->doc_save(host.user_data, EDITOR_DOC_CFG, "npc:second@world:wld/copy.npc", 0, NULL, 0)
              == EDITOR_HOST_OK
              && slurp_missing(root, "configs/wld/copy.npc"),
          "the last record removed: the file goes");
    check(strcmp(slurp(root, "pack/wld/npc.packsources"),
                 "// wld\nconfigs/rev/all.npc\nserver/scripts/wld/copy/configs/copy.npc\n") == 0,
          "and its line with it");
    check(strstr(slurp(root, "pack/rev/script.packsources"), "copy") == NULL, "no revision's list was written");

    host.vtable->session(host.user_data, 0);
    host.vtable->free_(host.user_data);
}

/* ---- the lists check (Editor_HostListsCheck) ---- */

struct problems
{
    int errors;
    int warnings;
    char said[4000];
};

static void
problem_note(
    void* context,
    int is_error,
    const char* file,
    int line,
    const char* subject,
    const char* message)
{
    struct problems* p = context;
    size_t const used = strlen(p->said);

    (void)message;
    p->errors += is_error;
    p->warnings += !is_error;
    snprintf(p->said + used, sizeof(p->said) - used, "%s %s:%d %s\n", is_error ? "E" : "W", file, line, subject);
}

static void
test_check(const char* scratch)
{
    static const char* const lists[] = { "script", "spawn", "underlay", "overlay", "idk", "inv", "loc", "enum",
                                         "npc", "obj", "param", "seq", "spotanim", "varbit", "varp", "varc",
                                         "hitsplat", "healthbar", "struct", "mapelement", "dbrow", "dbtable" };
    char root[1100];
    char rel[200];
    struct problems p;

    snprintf(root, sizeof(root), "%s/checked", scratch);
    for( size_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++ )
    {
        snprintf(rel, sizeof(rel), "pack/w/%s.packsources", lists[i]);
        put(root, rel, "// w\n");
    }
    put(root, "pack/w/script.packsources", "// w\nserver/scripts/w/a.rs2\n");
    put(root, "pack/w/npc.packsources", "// w\nconfigs/w/w.npc\n// unlisted: configs/w/later.npc a later quest\n");
    put(root, "server/scripts/w/a.rs2", "[proc,a]\n");
    put(root, "server/scripts/w/.revision", "w\n");
    put(root, "configs/w/w.npc", "[w]\n");
    put(root, "configs/w/later.npc", "[later]\n");
    put(root, "pack/w/npc.pack", "1=w\n");
    memset(&p, 0, sizeof(p));
    check(Editor_HostListsCheck(root, "w", problem_note, &p) == 0 && p.warnings == 0,
          "lists that name every file of the world's own folders, each there: nothing to say");

    put(root, "server/scripts/w/b.rs2", "[proc,b]\n");
    put(root, "configs/w/made_by_hand.loc", "[x]\n");
    put(root, "pack/w/npc.packsources", "// w\nconfigs/w/gone.npc\nconfigs/w/w.npc\n// unlisted: configs/w/later.npc a later quest\n");
    memset(&p, 0, sizeof(p));
    check(Editor_HostListsCheck(root, "w", problem_note, &p) == 1, "one list line whose file is gone: one error");
    check(strstr(p.said, "E pack/w/npc.packsources:2 configs/w/gone.npc\n") != NULL, "said at the list's line, about the gone file");
    check(p.warnings == 2 && strstr(p.said, "W server/scripts/w/b.rs2:1 server/scripts/w/b.rs2\n") != NULL
              && strstr(p.said, "W configs/w/made_by_hand.loc:1 configs/w/made_by_hand.loc\n") != NULL,
          "a script and a record file no list names: in no revconfig, each a warning");
    check(strstr(p.said, "later.npc") == NULL && strstr(p.said, "npc.pack:") == NULL && strstr(p.said, "npc.pack\n") == NULL,
          "a file a list's // unlisted: line names, and a file no list takes, are not said");

    put(root, "pack/w/varc.packsources", "");
    remove_rel(root, "pack/w/varc.packsources");
    memset(&p, 0, sizeof(p));
    check(Editor_HostListsCheck(root, "w", problem_note, &p) == 2 && strstr(p.said, "E pack/w/varc.packsources:0") != NULL,
          "a world list missing is an error");

    /* There is no replaces/ folder: a list line under one, or the folder
     * itself, is an error even when the file is there. */
    put(root, "pack/w/varc.packsources", "// w\n");
    put(root, "server/scripts/w/replaces/x/x.rs2", "[proc,x]\n");
    put(root, "pack/w/script.packsources", "// w\nserver/scripts/w/a.rs2\nserver/scripts/w/replaces/x/x.rs2\n");
    memset(&p, 0, sizeof(p));
    check(Editor_HostListsCheck(root, "w", problem_note, &p) == 3
              && strstr(p.said, "E pack/w/script.packsources:3 server/scripts/w/replaces/x/x.rs2\n") != NULL
              && strstr(p.said, "E server/scripts/w/replaces:0 server/scripts/w/replaces\n") != NULL,
          "a list line under replaces/ and the replaces/ folder are each an error");
    if( g_failures )
        fprintf(stderr, "%s", p.said);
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
    test_check(argv[1]);
    printf("editor_lists_test: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
