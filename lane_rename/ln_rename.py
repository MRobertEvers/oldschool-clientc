#!/usr/bin/env python3
"""
Rename the map editor's leftover "lane" wording to what each thing is today.

    python ln_rename.py <repo>                 dry run: what would change, counts
    python ln_rename.py <repo> --apply         rewrite files, rename files
    python ln_rename.py <repo> --check         only the final check (exit 1 on
                                               an unexpected remaining match)
    python ln_rename.py <repo> --check --all   ... and print every remaining match

Deterministic (files in `git ls-files` order, rules in table order) and
idempotent (no rule's output matches any rule's input). Nothing is replaced
by substring: identifiers are whole tokens [A-Za-z0-9_]+, words are whole
words, phrases are exact strings with word boundaries.

Every occurrence of /lane/i in the repository after --apply is accounted for
by exactly one rule below (UNRELATED words, OTHER senses by path, KEEP lines);
--check prints anything that is not, as UNEXPECTED.
"""
import os
import re
import subprocess
import sys
from collections import Counter, defaultdict

# ---------------------------------------------------------------------------
# 1. Words that contain the letters "lane" and are not the editor's lane.
#    Matched against the whole token (identifier or word) holding the match.
UNRELATED = re.compile(r'(?i)plane|cellane|clanenable')

# ---------------------------------------------------------------------------
# 2. Whole-identifier renames, everywhere in the repository (each of these
#    tokens is the map editor's alone: checked by the inventory).
IDENTS = [
    # group S: a session's build-and-launch setup (struct ToriRSMapEdLane)
    ('ToriRSMapEdLane', 'ToriRSMapEdSessionSetup'),
    ('ToriRSMapEdLaneRev', 'ToriRSMapEdLaunchRev'),
    ('TORIRSMAPED_LANE_PATH_MAX', 'TORIRSMAPED_SETUP_PATH_MAX'),
    ('ToriRSMapEd_LaneDefaults', 'ToriRSMapEd_SetupDefaults'),
    ('ToriRSMapEd_LaneValid', 'ToriRSMapEd_SetupValid'),
    ('ToriRSMapEd_SetLane', 'ToriRSMapEd_BindSetup'),
    ('ToriRSMapEd_LaneLaunchRev', 'ToriRSMapEd_SetupLaunchRev'),
    ('ToriRSMapEd_LanePlayAccount', 'ToriRSMapEd_SetupPlayAccount'),
    ('ToriRSMapEd_LaneWebPlayUrl', 'ToriRSMapEd_SetupWebPlayUrl'),
    ('ToriRSMapEd_LanePorts', 'ToriRSMapEd_BoundPorts'),
    ('ToriRSMapEd_LaneTakesMapInstances', 'ToriRSMapEd_SetupTakesMapInstances'),
    ('have_lane', 'have_setup'),
    ('play_wait_lane', 'play_wait_setup'),
    ('jobs_lane_path_env', 'jobs_setup_path_env'),
    ('jobs_lane_launchable', 'jobs_setup_launchable'),
    ('jobs_lane_pair', 'jobs_setup_pair'),
    ('jobs_lane_built', 'jobs_setup_built'),
    ('live_lane_from_env', 'live_setup_from_env'),
    ('live_lane_js5_port', 'live_setup_js5_port'),
    ('LaneDefaults', 'SetupDefaults'),
    ('play_lane', 'play_setup'),
    ('launch_lane', 'launch_setup'),
    ('dying_lane', 'dying_setup'),
    # group R: the session's own records in the editor's client
    ('editor_lanerecs', 'editor_sessionrecs'),
    ('SRC_EDITOR_EDITOR_LANERECS_H', 'SRC_EDITOR_EDITOR_SESSIONRECS_H'),
    ('Editor_LaneRecords_Attach', 'Editor_SessionRecords_Attach'),
    ('Editor_LaneRecords_Detach', 'Editor_SessionRecords_Detach'),
    ('Editor_LaneRecords_Define', 'Editor_SessionRecords_Define'),
    ('Editor_LaneRecords_Tick', 'Editor_SessionRecords_Tick'),
    ('Editor_LaneRecords_Name', 'Editor_SessionRecords_Name'),
    ('Editor_LaneRecords_Gone', 'Editor_SessionRecords_Gone'),
    ('g_lanerecs', 'g_sessionrecs'),
    ('LaneRec', 'SessionRec'),
    ('LaneRecMiss', 'SessionRecMiss'),
    ('k_lanerec_types', 'k_sessionrec_types'),
    ('LANEREC_KINDS', 'SESSIONREC_KINDS'),
    ('LANEREC_RETRY_TICKS', 'SESSIONREC_RETRY_TICKS'),
    ('lanerecs_doc', 'sessionrecs_doc'),
    ('lanerecs_find', 'sessionrecs_find'),
    ('lanerecs_decode', 'sessionrecs_decode'),
    ('lanerecs_world_ledger', 'sessionrecs_world_ledger'),
    ('lanerecs_slot', 'sessionrecs_slot'),
    ('lanerecs_resolve', 'sessionrecs_resolve'),
    ('lanerecs_ledger', 'sessionrecs_ledger'),
    ('lanerecs_compare', 'sessionrecs_compare'),
    ('lanerecs_absent', 'sessionrecs_absent'),
    # group W: the Live panel's restart (its UI name is Restart world)
    ('Editor_Live_RestartLane', 'Editor_Live_RestartWorld'),
    ('EDITOR_HK_FILE_RESTART_LANE', 'EDITOR_HK_FILE_RESTART_WORLD'),
    # group A: the Accounts panel's session line
    ('label_lane', 'label_session'),
]

# ---------------------------------------------------------------------------
# 3. Exact phrases (applied before words; word-bounded at both ends).
#    GLOBAL_PHRASES apply in every file (make targets and file names: every
#    caller, docs included; the old names are broken on purpose, no alias);
#    PHRASES only where the prose rules apply.
GLOBAL_PHRASES = [
    # make targets (group L: the --live-dir working folder's seed/pack goals)
    ('maped-lane-seed', 'maped-live-seed'),
    ('maped-lane-packs', 'maped-live-packs'),
]
PHRASES = [
    # the e2e harness's --live-dir folder (group L)
    ('lane/     the live dir', 'live/     the live dir'),
    ('A lane outside a session', 'A live dir outside a session'),
    ('$dir/lane', '$dir/live'),
    ('--live-dir lane/', '--live-dir live/'),
    ('lane ready:', 'live dir ready:'),
    # the UI's name for the restart (since 2026-12-13)
    ('Restart lane', 'Restart world'),
]

# Files renamed (old path -> new path), after the text pass.
RENAMES = [
    ('src/editor/editor_lanerecs.c', 'src/editor/editor_sessionrecs.c'),
    ('src/editor/editor_lanerecs.h', 'src/editor/editor_sessionrecs.h'),
    ('src/maped/lane-records.mk', 'src/maped/session-records.mk'),
]

# ---------------------------------------------------------------------------
# 4. Where a bare word lane/lanes is the editor's (group P: prose -> session;
#    and, in C code, the struct's variable -> setup). Paths are fnmatch-style
#    prefixes. A file listed here has EVERY bare lane word renamed except on
#    a line matching one of KEEP's patterns for it.
PROSE_FILES = [
    'src/torirsmaped/',
    'src/editor/',
    'src/maped/',
    'docs/AGENT_API.md',
    'docs/MAPED_HOTKEYS.md',
    'tools/check_maped.expect',
    'profiles/osrs243-mapeditor-web.ini',
    'profiles/osrs243-mapeditor.ini',
    'profiles/torirs-mapeditor-web.ini',
    'profiles/torirs-mapeditor.ini',
]
# Files where `lane` in C CODE (not a comment or a string) is the struct's
# variable and becomes `setup`. Elsewhere code `lane` is kept (it is another
# lane: a noise hash's, a hash's four lanes).
CODE_SETUP_FILES = None  # computed: PROSE_FILES' .c/.h files minus CODE_KEEP_FILES
CODE_KEEP_FILES = [
    'src/editor/panels/edpanel_ops.c',            # the noise hash's lane argument
    'src/torirsmaped/torirs_maped_catalog_persist.c',  # a hash's four lanes
]

# Lines OUTSIDE PROSE_FILES where the editor's lane is meant (group P).
PROSE_LINES = [
    ('src/app.c', r"editor server's \(lane play_user\)"),
    ('src/app/app_map_editor.c', r"The lane's records|A lane record|the lane's play account|A square from a lane|a lane \(or one DOC_CREATE|an open lane square"),
    ('src/engine/cache_provider.h', r"the map editor's lane"),
    ('src/engine/dat2/task_dat2_loc_load.c', r"map editor's lane made"),
    ('src/engine/dat2/task_dat2_npc_load.c', r"map editor's lane made"),
    ('src/engine/dat2/task_dat2_obj_load.c', r"map editor's lane made"),
    ('src/torirsserver/torirs_server_control.h', r"editor then boots the lane"),
    ('tools/websession/websession.py', r"ToriRSMapEd_LanePlayAccount"),
    ('src/agent/agent_verbs_editor.c', r"ToriRSMapEd_LanePorts"),
]

# ---------------------------------------------------------------------------
# 5. KEEP: lines inside PROSE_FILES (or PROSE_LINES files) that keep "lane",
#    each with its reason. (path prefix, line regex, reason)
KEEP = [
    # persisted / external old spellings, read on purpose (ALLOW LIST: each
    # exists to name the old spelling; approved to keep)
    ('src/torirsmaped/torirs_maped_main.c', r'--lane|editor lanes were replaced', 'refuses the old --lane flag'),
    ('src/editor/editor_scenes.c', r'"lane"|editor had lanes|the lane it was', 'reads the old scene segment'),
    ('src/editor/editor_scenes.h', r'lane +read and dropped|named the lane it was made|lane segment', 'documents the old scene segment'),
    ('src/editor/test/editor_scenes_test.c', r'lane segment|lane working|had lanes named its lane', 'tests the old scene segment'),
    ('src/torirsmaped/torirs_mapedctl_main.c', r"editor lane's segment, removed with lanes", 'old scene segment'),
    ('src/editor/editor_hotkeys.c', r'"file\.restart_lane"|Restart lane is Restart world', 'the stored hotkey id'),
    ('docs/AGENT_API.md', r'file\.restart_lane', 'the action id'),
    ('docs/MAPED_HOTKEYS.md', r'file\.restart_lane|was Restart lane', 'the action id'),
    ('src/', r'lane%drun|lane<game\s*port>run|lane43620run|"lane" ?%', 'the default play password (a value on disk)'),
    ('src/torirsmaped/torirs_maped_accounts.c', r'"lane", "play_(user|pass)"', 'accounts.ini [lane] (patch adds the reader)'),
    ('src/torirsmaped/test/accounts_test.c', r'\[lane\]|"lane", "session"', 'tests the accounts.ini [lane] reader'),
    ('src/torirsmaped/torirs_maped_accounts.c', r'sessions replaced lanes|was \[lane\]|"lane", "session"', 'reads accounts.ini [lane] as [session]'),
    # stale user instructions: the patch rewrites these sentences
    ('docs/AGENT_API.md', r'\[editor:boot\] lane=|build/lanes/<lane>|<lane>/live', 'rewritten by the patch'),
    # a quoted section title of a history doc, so the reference resolves
    ('', r'MAPED_STATUS\.md "[^"]*[Ll]ane', 'quotes a MAPED_STATUS.md section title'),
    # history: removed things named as they were
    ('src/torirsmaped/torirs_maped.h', r"editor lanes' LANE_|sessions replace lanes|CAP_LANES_V2|CAP_LANE_HANDOUT|ignored the lane and", 'retired wire numbers'),
    ('src/torirsmaped/torirs_maped_revconfig.h', r'What replaces lanes', 'a design section title'),
    ('src/editor/panels/edpanel_changes.c', r'What replaces lanes', 'a design section title'),
    ('src/torirsmaped/torirs_maped_links_wire.c', r"lanes' wire", 'removed file'),
    ('src/editor/panels/edpanel_problems.c', r"Lanes panel's list", 'removed panel'),
    ('src/editor/test/editor_workbench_test.c', r"Lanes panel's|which lane every launch|Lane from main", 'history'),
    # other senses inside the editor's files
    ('src/editor/test/builder_test.c', r'lanes: 0 of 3 compiled', "a sample of an old sscompile's output"),
    ('src/editor/editor_host_local.c', r'win32 lanes|XP lane|Android lane', 'platform lanes'),
    ('src/maped/agent.mk', r'Windows lanes', 'platform lanes'),
    ('src/torirsmaped/torirs_maped_build.c', r"Windows lane's names", 'platform lanes'),
    ('src/torirsmaped/torirs_maped_catalog.c', r'web lane', 'platform lanes'),
    ('src/torirsmaped/torirs_maped_catalog.h', r'win32 lanes|on the lanes', 'platform lanes'),
    ('src/editor/editor_vars.c', r"editor_alloc\.c's lanes", 'allocator lanes'),
    ('src/editor/panels/edpanel_ops.c', r'lane', 'a noise hash lane'),
    ('src/editor/panels/edpanel_ops.h', r'a sunken lane', 'a road'),
    ('src/torirsmaped/torirs_maped_catalog_persist.c', r'lane', "a hash's lanes"),
    ('tools/check_maped.expect', r'Which renderer each lane', 'platform lanes'),
]

# ---------------------------------------------------------------------------
# 6. OTHER senses and history, by path: every remaining match in these is
#    expected. (path prefix, reason)
OTHER = [
    ('3rd/toridraw/', 'SIMD / renderer lanes'),
    ('3rd/trspk/', 'renderer lanes'),
    ('3rd/rscache/', 'content/revision lanes; history of editor lanes'),
    ('benchmarks/', 'SIMD lanes'),
    ('docs/', 'other lanes (platform, revision, game, gate) and lane-era history'),
    ('src/platform/', 'platform lanes'),
    ('src/plugin/', 'plugin lanes'),
    ('src/plugin_chrome/', 'plugin lanes'),
    ('src/replay/', 'replay timeline lanes'),
    ('src/engine/', 'cache/build lanes'),
    ('src/render/', 'renderer lanes'),
    ('src/ui/', 'ui lanes (inv drag)'),
    ('src/world/', 'revision lanes'),
    ('src/game/', 'revision lanes'),
    ('src/main/', 'platform lanes; history'),
    ('src/app', 'platform / compute lanes'),
    ('src/torirsserver/', 'scriptrun/live server lanes; history'),
    ('src/serverscript/', 'history of editor lanes'),
    ('src/net/', 'revision lanes'),
    ('src/js5/', 'js5 queue lanes'),
    ('src/websiteserver/', 'deploy lane= key'),
    ('src/bootmanifest/', 'refuses [editor:boot] lane='),
    ('src/agent/', 'the input lane'),
    ('src/', 'other lanes'),
    ('script/', 'quest driver / plugin lanes'),
    ('test/', 'quest lanes'),
    ('tools/', 'platform / gate / perf lanes; deploy --lane'),
    ('manifests/', 'platform lanes'),
    ('profiles/', 'platform lanes'),
    ('revconfig/', 'plugin lanes'),
    ('', 'other lanes (top level, build scripts)'),
]

# Docs that name removed lane-era code and paths (history: untouched). They
# fall under OTHER('docs/'); listed so the summary can say so.
HISTORY_DOCS = [
    'docs/MAPED_STATUS.md', 'docs/MAPED_ROADMAP.md', 'docs/MAPED_IMPLEMENTATION.md',
    'docs/MAPED_DESIGN.html', 'docs/MAP_EDITOR_PLAN.md', 'docs/NPC_EDITOR_DESIGN.md',
    'docs/QUEST_TUTORIAL.md', 'docs/QUEST_TUTORIAL_SCRIPTS.md', 'docs/serverpack.md',
    'docs/PACK_REVCONFIG.md', 'docs/MAPED_SESSIONS.md',
]
OTHER[0:0] = [(p, 'lane-era history doc (names removed code and paths)') for p in HISTORY_DOCS]

# ---------------------------------------------------------------------------
TOKEN = re.compile(r'[A-Za-z0-9_]+')
HAS_LANE = re.compile(r'(?i)lane')
WORD_CASES = {'lane': 'session', 'lanes': 'sessions', 'Lane': 'Session', 'Lanes': 'Sessions',
              'LANE': 'SESSION', 'LANES': 'SESSIONS'}


def starts(path, prefixes):
    return any(path.startswith(p) for p in prefixes)


def keep_reason(path, line):
    for p, rx, why in KEEP:
        if path.startswith(p) and re.search(rx, line):
            return why
    return None


def other_reason(path):
    for p, why in OTHER:
        if path.startswith(p):
            return why
    return None


def c_regions(text):
    """Per character: 'c' code, 'm' comment, 's' string/char literal."""
    kind = bytearray(b'c' * len(text))
    i, n = 0, len(text)
    while i < n:
        ch = text[i]
        if text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            kind[i:j] = b'm' * (j - i)
            i = j
        elif text.startswith('//', i):
            j = text.find('\n', i)
            j = n if j < 0 else j
            kind[i:j] = b'm' * (j - i)
            i = j
        elif ch == '"' or ch == "'":
            j = i + 1
            while j < n and text[j] != ch and text[j] != '\n':
                j += 2 if text[j] == '\\' else 1
            j = min(j + 1, n)
            kind[i:j] = b's' * (j - i)
            i = j
        else:
            i += 1
    return kind


def line_regions(line, in_block):
    """c_regions for one line that starts inside a block comment or not."""
    if not in_block:
        return c_regions(line)
    j = line.find('*/')
    if j < 0:
        return bytearray(b'm' * len(line))
    return bytearray(b'm' * (j + 2)) + c_regions(line[j + 2:])


def code_ref(text, a, b):
    """In a comment: `lane` used as the variable (lane->x, lane.x, &lane,
    *lane, `lane`), which becomes `setup` like the code it names."""
    after = text[b:b + 2]
    before = text[a - 1:a] if a > 0 else ''
    if after == '->' or (after[:1] == '.' and after[1:2].isalpha() and after[1:2].islower()):
        return True
    if before in ('&', '*', '`') :
        return True
    return False


def rewrite(path, text, counts, code_setup, renamed=None):
    """Return the new text. counts[(group, old, new)] += 1 per replacement."""
    ident_map = dict(IDENTS)
    is_c = path.endswith('.c') or path.endswith('.h')
    regions = c_regions(text) if is_c else None
    prose_file = starts(path, PROSE_FILES)
    prose_line_rx = [rx for p, rx in PROSE_LINES if path == p]
    lines = text.split('\n')
    out_lines = []
    off = 0
    for line in lines:
        line_start = off
        off += len(line) + 1
        if not HAS_LANE.search(line):
            out_lines.append(line)
            continue
        orig = line
        # A KEEP line keeps its WORDS (comments, strings); identifiers, make
        # targets and the struct's variable in code are renamed on it too.
        kept = keep_reason(path, line)
        in_scope = prose_file or any(re.search(rx, line) for rx in prose_line_rx)
        prose_here = in_scope and not kept
        # phrases first
        for old, new in GLOBAL_PHRASES:
            pat = re.compile(r'(?<![A-Za-z0-9_])' + re.escape(old) + r'(?![A-Za-z0-9_])')
            line, k = pat.subn(new, line)
            if k:
                counts[('phrase', old, new)] += k
        if prose_here:
            for old, new in PHRASES:
                pat = re.compile(r'(?<![A-Za-z0-9_])' + re.escape(old) + r'(?![A-Za-z0-9_])')
                line, k = pat.subn(new, line)
                if k:
                    counts[('phrase', old, new)] += k
        if is_c and code_setup:
            in_block = (line_start < len(regions) and chr(regions[line_start]) == 'm'
                        and not line.lstrip().startswith('/*') and not line.lstrip().startswith('//'))
            lreg = line_regions(line, in_block)
        res = []
        last = 0
        for m in TOKEN.finditer(line):
            tok = m.group(0)
            if not HAS_LANE.search(tok):
                continue
            if UNRELATED.search(tok):
                continue
            new = None
            grp = None
            if tok in ident_map:
                new, grp = ident_map[tok], 'ident'
            elif tok == 'lane' and kept and in_scope and is_c and code_setup and chr(lreg[m.start()]) == 'c':
                new, grp = 'setup', 'code'
            elif tok in WORD_CASES and prose_here:
                # position in the ORIGINAL text is unreliable after phrase
                # subs; regions only matter for C files, where phrases do not
                # occur in code. Map by the token's column on the line.
                if is_c and code_setup:
                    region = chr(lreg[m.start()])
                else:
                    region = 'm'
                if region == 'c':
                    if tok == 'lane':
                        new, grp = 'setup', 'code'
                    else:
                        new, grp = None, None   # reported by the check
                elif region in ('m', 's') and tok == 'lane' and is_c and code_setup and code_ref(line, m.start(), m.end()):
                    new, grp = 'setup', 'code-in-comment'
                else:
                    new, grp = WORD_CASES[tok], 'prose'
            if new is not None:
                res.append(line[last:m.start()])
                res.append(new)
                last = m.end()
                counts[(grp, tok, new)] += 1
        res.append(line[last:])
        new_line = ''.join(res)
        if new_line != orig and renamed is not None:
            renamed.append((path, orig.strip()))
        out_lines.append(new_line)
    return '\n'.join(out_lines)


def git_files(repo):
    out = subprocess.run(['git', '-C', repo, 'ls-files', '-z'], capture_output=True).stdout
    return [p for p in out.decode('utf-8', 'replace').split('\0') if p]


def read(repo, path):
    full = os.path.join(repo, path)
    if not os.path.isfile(full) or os.path.islink(full):
        return None
    with open(os.path.join(repo, path), 'rb') as f:
        data = f.read()
    if b'\0' in data[:8192]:
        return None
    return data


HERE = os.path.dirname(os.path.abspath(__file__))
ALLOW_OTHER = os.path.join(HERE, 'allow_other.tsv')      # OTHER lines seen at the proof
SEEN_RENAMED = os.path.join(HERE, 'seen_renamed.tsv')   # lines the proof renamed


def load_keys(path):
    keys = set()
    if os.path.exists(path):
        with open(path, encoding='utf-8') as f:
            for line in f:
                keys.add(line.rstrip('\n'))
    return keys


def key(path, line):
    return path + '\t' + line.strip().replace('\t', ' ')


def classify_remaining(repo, files, show_all, write_allow=False):
    """The final check: every /lane/i left, and the rule that accounts for it.

    UNEXPECTED: a match where the editor's rules apply and nothing kept it
    (a rule missed it). NEW: a match on an OTHER path on a line the proof
    tree did not have (allow_other.tsv): another sense, or the editor's lane
    added since; printed for a decision. Returns (unexpected, new)."""
    unexpected = 0
    new_count = 0
    per_rule = Counter()
    allow = load_keys(ALLOW_OTHER)
    seen = []
    for path in files:
        data = read(repo, path)
        if data is None:
            continue
        text = data.decode('utf-8', 'replace')
        if not HAS_LANE.search(text):
            continue
        for ln, line in enumerate(text.split('\n'), 1):
            if not HAS_LANE.search(line):
                continue
            for m in re.finditer(r'[A-Za-z0-9_]*(?i:lane)[A-Za-z0-9_]*', line):
                tok = m.group(0)
                if UNRELATED.search(tok):
                    per_rule['U  unrelated word (plane, Miscellaneous, VarClanEnable)'] += 1
                    continue
                why = keep_reason(path, line)
                prose_line = any(p == path and re.search(rx, line) for p, rx in PROSE_LINES)
                if why:
                    rule = 'K  KEEP: ' + why
                elif starts(path, PROSE_FILES) or prose_line:
                    unexpected += 1
                    print('UNEXPECTED %s:%d: %s' % (path, ln, line.strip()[:160]))
                    continue
                else:
                    rule = 'O  OTHER: ' + other_reason(path)
                    k = key(path, line)
                    seen.append(k)
                    if allow and k not in allow:
                        new_count += 1
                        print('NEW %s:%d: [%s] %s' % (path, ln, rule[3:], line.strip()[:150]))
                        continue
                per_rule[rule] += 1
                if show_all:
                    print('%s:%d: [%s] %s' % (path, ln, rule, line.strip()[:140]))
    if write_allow:
        with open(ALLOW_OTHER, 'w', encoding='utf-8', newline='\n') as f:
            for k in sorted(set(seen)):
                f.write(k + '\n')
        print('wrote %s (%d lines)' % (ALLOW_OTHER, len(set(seen))))
    print('-- remaining /lane/i, expected, by rule --')
    for rule, n in sorted(per_rule.items()):
        print('%6d  %s' % (n, rule))
    print('%6d  total expected' % sum(per_rule.values()))
    print('NEW (outside the allow list, for a decision): %d' % new_count)
    print('UNEXPECTED (a rule missed it): %d' % unexpected)
    return unexpected, new_count


def main():
    args = sys.argv[1:]
    repo = args[0]
    apply = '--apply' in args
    check_only = '--check' in args
    show_all = '--all' in args
    write_allow = '--write-allow' in args
    files = git_files(repo)
    if check_only:
        u, n = classify_remaining(repo, files, show_all, write_allow)
        sys.exit(1 if u else (3 if n else 0))
    counts = Counter()
    changed = []
    renamed = []
    for path in files:
        data = read(repo, path)
        if data is None:
            continue
        text = data.decode('utf-8', 'surrogateescape')
        if not HAS_LANE.search(text):
            continue
        code_setup = (path.endswith('.c') or path.endswith('.h')) and starts(path, PROSE_FILES) \
            and path not in CODE_KEEP_FILES
        new = rewrite(path, text, counts, code_setup, renamed)
        if new != text:
            changed.append(path)
            if apply:
                with open(os.path.join(repo, path), 'wb') as f:
                    f.write(new.encode('utf-8', 'surrogateescape'))
    for old, new in RENAMES:
        if os.path.exists(os.path.join(repo, old)):
            counts[('file', old, new)] += 1
            if apply:
                subprocess.run(['git', '-C', repo, 'mv', old, new], check=True)
    print('-- replacements (group, old -> new: count) --')
    by_group = defaultdict(int)
    for (grp, old, new), n in sorted(counts.items()):
        print('%-16s %-40s -> %-40s %5d' % (grp, old, new, n))
        by_group[grp] += n
    print('-- totals --')
    for g, n in sorted(by_group.items()):
        print('%-16s %6d' % (g, n))
    print('files changed: %d' % len(changed))
    # Mapping entries this tree no longer has: reported, not an error.
    used = {(old, new) for (_, old, new) in counts}
    missing = [o for o, n in IDENTS + GLOBAL_PHRASES + PHRASES if (o, n) not in used] + \
              [o for o, n in RENAMES if ('file', o, n) not in {(g, a, b) for (g, a, b) in counts}]
    print('mapping entries not found in this tree (reported, not an error): %s'
          % (', '.join(missing) if missing else 'none'))
    # Lines renamed that the proof tree did not have: in scope by rule, listed for review.
    seen_before = load_keys(SEEN_RENAMED)
    if seen_before:
        fresh = [k for k in renamed if key(*k) not in seen_before]
        print('renamed lines the proof tree did not have (review): %d' % len(fresh))
        for path, line in fresh:
            print('  RENAMED-NEW %s: %s' % (path, line[:150]))
    if write_allow:
        with open(SEEN_RENAMED, 'w', encoding='utf-8', newline='\n') as f:
            for k in sorted({key(*k) for k in renamed}):
                f.write(k + '\n')
        print('wrote %s' % SEEN_RENAMED)
    if apply:
        # The allow list is written by --check --write-allow on the finished
        # tree (script and patch), never here.
        u, n = classify_remaining(repo, git_files(repo), show_all, False)
        sys.exit(1 if u else (3 if n else 0))


if __name__ == '__main__':
    main()
