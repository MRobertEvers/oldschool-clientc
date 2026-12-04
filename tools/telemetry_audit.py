#!/usr/bin/env python3
"""The telemetry gate (`make -C src check-telemetry`): src/telemetry/telemetry.h is the client's one telemetry module.

    tools/telemetry_audit.py <src dir>

Fails (a line per finding, `total N` last, N > 0) when:
  1. a source in src/telemetry/telemetry_sources.h has no row in docs/TELEMETRY.md's sources table
     (a "| `name` |" cell), or an alias in telemetry.c's table is not named in the doc; or the other way:
     a row of the doc's sources or aliases table names a source or an alias that is gone; or a retired id
     (RETIRED_<n>) is compiled anywhere or used outside the module;
  2. an alias environment variable is read with getenv outside the module (src/telemetry/) -- each is read
     once, at ToriTelemetry_Init, into the mask; a test may still set or read one (*/test/*);
  3. a line with a ported telemetry prefix (LINE_PREFIXES below) is printed outside the module's output
     path -- TORIRS_REPORT / TORIRS_ERR / TORIRS_LOG / fprintf(stderr, ...) instead of TORI_TELEM_LINE;
  4. ToriPlatformWeb_Telemetry (the page signal) is called for anything but the events the page acts on.
Allowed exceptions are listed below with their reason, each by file and a fragment of its line.
"""
import os
import re
import sys

# Prefixes of lines a ported source says: printed only through TORI_TELEM_LINE.
LINE_PREFIXES = (
    "uitree: steady", "scan_meter:", "scan_meter_site:", "es2_frame:", "es3_frame:", "world_stuck:",
    "rebuild_timing:", "rebuild_after:", "rebuild_marks", "rebuild_series:", "rebuild_frames:",
    "world_rebuild_pair:", "world_rebuild_timeline:", "world_load_timing:", "world_swap:", "io_budget: slow read",
    "io_budget: %s run_once", "[fps]", "[pacer]", "pacer: %s", "draw: %d of", "[damage]", "hotkey_edges:",
    "swap: mean", "ondemand: wire", "worldmap picker:", "trspk: %s holds",
)
# The page signals: events the host page ACTS on (src/web/torirs_host.js), sent whatever telemetry says.
SIGNAL_KINDS = ('"gpu_world_alloc"', '"gpu_world_black"', 'kind, ES2_BLACK', 'kind, ES3_BLACK')
# (file suffix, fragment): a line the rules above would flag that is right as it is.
EXCEPTIONS = (
    # Strict mode's abort carries this line whatever telemetry says: it is the error, not a report.
    ("main/main_trace.c", "TORIRS_ERR(MAIN_TRACE_UITREE_LINE"),
    # ToriMem's own line where no host installed its big-block hook (servers, tools, tests).
    ("mem/torirs_mem.c", "TORIMEM_BIG_BLOCK_LINE"),
)


def read(path):
    with open(path, errors="replace") as f:
        return f.read()


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip())
        return 2
    src = os.path.abspath(argv[1])
    repo = os.path.dirname(src)
    findings = []
    sources_h = read(os.path.join(src, "telemetry", "telemetry_sources.h"))
    rows = re.findall(r'^[ \t]+X\(\s*(\w+),\s*"([a-z0-9_]+)",\s*\w+,\s*([^,]+),', sources_h, re.M)
    names = [n for i, n, _ in rows if not i.startswith("RETIRED_")]
    for i, n, platforms in rows:
        if i.startswith("RETIRED_") and (n != "retired_" + i[8:] or platforms.strip() != "0"):
            findings.append(f"telemetry_sources.h: {i} must be named \"retired_{i[8:]}\" and compiled nowhere (0)")
    tel_c = read(os.path.join(src, "telemetry", "telemetry.c"))
    aliases = sorted(set(re.findall(r'\{\s*"(TORIRS_[A-Z0-9_]+)",\s*TORI_TELEM_SRC_', tel_c)))
    doc_path = os.path.join(repo, "docs", "TELEMETRY.md")
    doc = read(doc_path) if os.path.exists(doc_path) else ""
    if not doc:
        findings.append("docs/TELEMETRY.md: missing")
    for n in names:
        if f"| `{n}` |" not in doc:
            findings.append(f"docs/TELEMETRY.md: source `{n}` has no row")
    for a in aliases:
        if a not in doc:
            findings.append(f"docs/TELEMETRY.md: alias {a} is not named")
    # The doc's own tables, the other way: a row for a source or an alias that is gone.
    section = lambda title: doc.split("## " + title, 1)[1].split("\n## ", 1)[0] if "## " + title in doc else ""
    for n in re.findall(r'^\| \d+ \w+ \| `([a-z0-9_]+)` \|', section("Sources"), re.M):
        if n not in names:
            findings.append(f"docs/TELEMETRY.md: a sources row for `{n}`, which is not a source")
    for a in re.findall(r'^\| (TORIRS_[A-Z0-9_]+) \|', section("Aliases"), re.M):
        if a not in aliases:
            findings.append(f"docs/TELEMETRY.md: an aliases row for {a}, which is not an alias")

    getenv_rx = re.compile(r'getenv\(\s*"(' + "|".join(re.escape(a) for a in aliases) + r')"\s*\)')
    print_rx = re.compile(r'(TORIRS_REPORT|TORIRS_ERR|TORIRS_LOG|fprintf\(\s*stderr\s*,)\s*\(?\s*"(?:' +
                          "|".join(re.escape(p) for p in LINE_PREFIXES) + r')')
    signal_rx = re.compile(r'ToriPlatformWeb_Telemetry\(\s*')
    for root, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if not d.startswith("build") and d not in ("test", "torirsserver")]
        for fn in files:
            if not fn.endswith((".c", ".h")):
                continue
            path = os.path.join(root, fn)
            rel = os.path.relpath(path, src)
            if rel.startswith("telemetry" + os.sep):
                continue
            text = read(path)
            for m in re.finditer(r'TORI_TELEM_SRC_RETIRED_\d+|TORI_TELEM_ON\(\s*RETIRED_\d+', text):
                line = text.count("\n", 0, m.start()) + 1
                findings.append(f"{rel}:{line}: a retired telemetry id used: {m.group(0)}")
            for m in getenv_rx.finditer(text):
                line = text.count("\n", 0, m.start()) + 1
                findings.append(f"{rel}:{line}: getenv(\"{m.group(1)}\") outside the module (an alias: read it at Init)")
            for m in print_rx.finditer(text):
                line_no = text.count("\n", 0, m.start()) + 1
                line = text.splitlines()[line_no - 1]
                if any(rel.endswith(f) and frag in line for f, frag in EXCEPTIONS):
                    continue
                findings.append(f"{rel}:{line_no}: a telemetry line printed outside the module: {line.strip()[:90]}")
            if rel == os.path.join("platform", "platform_web_telemetry.c") or rel.endswith("platform_web_telemetry.h"):
                continue
            for m in signal_rx.finditer(text):
                after = text[m.end():m.end() + 60]
                if not after.startswith(SIGNAL_KINDS):
                    line = text.count("\n", 0, m.start()) + 1
                    findings.append(f"{rel}:{line}: ToriPlatformWeb_Telemetry for an event the page does not act on "
                                    f"(use TORI_TELEM_EVENT)")
    for f in findings:
        print(f)
    print(f"total {len(findings)}")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
