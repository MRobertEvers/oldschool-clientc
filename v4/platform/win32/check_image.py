#!/usr/bin/env python3
"""Would Windows start this file? What can be read in it without a Windows machine:

  python3 v4/platform/win32/check_image.py LANE BINUTILS_PREFIX torirs4.exe        (make check-image)

  format      32-bit x86 for win32, x86-64 for win64
  version     the subsystem's: XP starts nothing that asks for more than 5.01, and Windows 11 nothing with 10.0
  libraries   win32: only those that Windows XP SP3 has. Either lane: none of MinGW's
  functions   win32: only those in xp_functions.txt. One that a DLL of XP has not, and XP shows "The procedure entry
              point ... could not be located" and starts nothing. A new name goes into the list when
              somebody has looked it up: Microsoft's page of a function says since when it is there. One that came
              later is asked for by GetProcAddress, as src/platform/platform_win32_timing.c does
  memory      .data and .bss are the process's own from its start, touched or not (tools/mem64/statics.sh)
"""
import os, re, subprocess, sys

XP_FUNCTIONS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "xp_functions.txt")
LANES = {"win32": ("pei-i386", "5.1"), "win64": ("pei-x86-64", "6.0")}
MINGW = re.compile(r"libgcc_s|libwinpthread|libstdc\+\+|sdl", re.I)
MAX_STATIC_MB = 1.55


def run(tool, *args):
    return subprocess.run([tool, *args], check=True, capture_output=True, text=True).stdout


def read_imports(headers):
    """{library: functions}"""
    imports, library = {}, None
    for line in headers.split("\n"):
        named = re.search(r"DLL Name: (\S+)", line)
        if named:
            library = imports.setdefault(named.group(1).lower(), set())
        elif not line.strip():
            library = None
        else:
            function = re.match(r"\s+[0-9a-f]+\s+(?:<none>|[0-9a-f]+)\s+(?:[0-9a-f]+\s+)?(\w+)\s*$", line)
            if function and library is not None:
                library.add(function.group(1))
    return imports


def read_known():
    known = {}
    for line in open(XP_FUNCTIONS, encoding="utf-8"):
        line = line.split("#")[0]
        if ":" in line:
            library, functions = line.split(":")
            known.setdefault(library.strip(), set()).update(functions.split())
    return known


def main(lane, prefix, path):
    bad = []
    headers = run(prefix + "objdump", "-p", path)
    form = re.search(r"file format (\S+)", run(prefix + "objdump", "-f", path)).group(1)
    version = ".".join(re.search(name + r"\s+(\d+)", headers).group(1) for name in ("MajorSubsystemVersion", "MinorSubsystemVersion"))
    if form != LANES[lane][0]:
        bad.append("it is %s, not %s" % (form, LANES[lane][0]))
    if version != LANES[lane][1]:
        bad.append("its subsystem has the version %s, not %s" % (version, LANES[lane][1]))
    imports = read_imports(headers)
    if not imports or not all(imports.values()):
        bad.append("its imports cannot be read")
    known = read_known()
    for library, functions in sorted(imports.items()):
        if MINGW.search(library):
            bad.append("it needs %s, which no Windows has" % library)
        elif lane == "win32" and library not in known:
            bad.append("it needs %s, which is not in Windows XP SP3's set" % library)
        elif lane == "win32":
            bad += ["%s: %s is not in xp_functions.txt: does XP have it?" % (library, f) for f in sorted(functions - known[library])]
    sections = re.findall(r"^\s*\d+ \.(?:data|bss)\s+([0-9a-f]+)", run(prefix + "objdump", "-h", path), re.M)
    static_mb = sum(int(size, 16) for size in sections) / 1048576
    if static_mb > MAX_STATIC_MB:
        bad.append("%.2f MB of .data and .bss, %.2f allowed" % (static_mb, MAX_STATIC_MB))
    for line in bad:
        print("check-image: %s: %s" % (os.path.basename(path), line))
    if bad:
        sys.exit(1)
    print("check-image: ok: %s, subsystem %s, %d functions of %d libraries, %.2f MB of .data and .bss"
          % (form, version, sum(map(len, imports.values())), len(imports), static_mb))


main(*sys.argv[1:])
