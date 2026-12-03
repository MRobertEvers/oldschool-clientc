#!/usr/bin/env python3
"""The compiled-out check for the client's telemetry (src/telemetry/telemetry.h).

    tools/telemetry_symbols_audit.py <objdir of a TELEMETRY=0 build> [<binary>]

A build made with `make TELEMETRY=0` must leave the frame path with nothing
of the module in it: no object on that path may refer to a ToriTelemetry_*
function or a g_tori_telem_* variable. Only the module itself (telemetry.o),
the plugin bridge and the agent API -- which answer "not compiled in" through
the module's read-only entries -- may. With a binary, its own symbol table is
checked the same way: what the link kept of the module, by name.

Prints one line per object that refers to the module and should not, and a
`total N` line last; exit status 1 when N is not 0.
"""
import os
import re
import subprocess
import sys

# Objects allowed to name the module in a build without it: the module, and
# the two readers that report "not compiled in" through its registry.
ALLOWED = (
    "telemetry.o",
    "app_plugin_bridge.o",
    "torirs_plugin_bridge.o",
    "agent_verbs_game.o",
)
# What a compiled-out binary may keep: the registry's read-only answers and
# the arithmetic the Status page's reader shares, never a hook.
ALLOWED_IN_BINARY = re.compile(
    r"^_?ToriTelemetry_(Compiled|Master|Mask|Level|Value|Sinks|SetSinks|SourceName|SourceClass|ClassName|"
    r"SourceFind|SourceHere|SourceWanted|SetSource|SetMaster|Init|SetClock|Rates|Snapshot|Calibrate|Costs|"
    r"SetCosts|NoteUpload|RingCopy|FrameBegin|FrameWorkEnd|FrameBeginUs|FrameWorkEndUs|FormatCost|"
    r"FormatHeaviest|FormatSource)$")
HOOK = re.compile(r"\b_?(ToriTelemetry_[A-Za-z]+|g_tori_telem_[a-z_]+)\b")


def nm(path):
    for tool in ("llvm-nm", "nm"):
        try:
            out = subprocess.run([tool, path], capture_output=True, text=True, check=False)
        except FileNotFoundError:
            continue
        if out.returncode == 0:
            return out.stdout
    return ""


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip())
        return 2
    objdir = argv[1]
    bad = 0
    for name in sorted(os.listdir(objdir)):
        if not name.endswith(".o") or name in ALLOWED:
            continue
        refs = set()
        for line in nm(os.path.join(objdir, name)).splitlines():
            parts = line.split()
            if len(parts) >= 2 and parts[-2] in ("U", "u"):
                m = HOOK.search(parts[-1])
                if m:
                    refs.add(m.group(1))
        # The frame clock's two calls are behaviour's (the frame history and
        # the pacer read the values they hand over), compiled to empty calls.
        refs.discard("ToriTelemetry_FrameBegin")
        refs.discard("ToriTelemetry_FrameWorkEnd")
        refs.discard("ToriTelemetry_Init")
        refs.discard("ToriTelemetry_SetClock")
        refs.discard("ToriTelemetry_Level")
        # Boot-time reads, once: the saved master and a valued alias.
        refs.discard("ToriTelemetry_MasterFromEnvironment")
        refs.discard("ToriTelemetry_SetMaster")
        refs.discard("ToriTelemetry_AliasValue")
        if refs:
            print(f"{name}: {' '.join(sorted(refs))}")
            bad += 1
    if len(argv) > 2:
        for line in nm(argv[2]).splitlines():
            parts = line.split()
            if not parts:
                continue
            sym = parts[-1]
            if HOOK.search(sym) and not ALLOWED_IN_BINARY.match(sym):
                print(f"{os.path.basename(argv[2])}: keeps {sym}")
                bad += 1
    print(f"total {bad}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
