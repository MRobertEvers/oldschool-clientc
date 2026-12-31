"""The VM's own instruction set: canonical instructions, and every dialect's map onto it.

A cache spells a command with a WIRE id, and what a wire id means depends on the
era of the cache (rev 229 CC_CREATE pops three ints, rev 230 four; wire 51 is
SWITCH in the 634 client and GET_VARC_LONG in OldSchool). The interpreter never
sees a wire id. Each dialect is a table from wire id to CANONICAL INSTRUCTION,
applied once when a script is loaded (CS2VM2_ScriptResolveDialect); the loaded
script, the jit, the interpreter's switch and the host request kinds all work
in the canonical numbering, which is dense (0 .. CS2_OP_COUNT-1) and belongs to
the VM alone: no cache spells it and no revision defines it.

Naming (stated again at the top of the generated cs2_opcode.h):

  * An instruction whose meaning is the same in every era keeps the OldSchool
    command's name: PUSH_CONSTANT_INT, CC_SETHIDE, INV_GETOBJ.
  * An OldSchool command whose stack shape changed between OldSchool eras is a
    family of versioned instructions, numbered in the order the eras introduced
    them: CC_CREATE_V1 (three arguments, through rev 229) and CC_CREATE_V2 (the
    is_nested flag, rev 230 on). Neither keeps the bare name, so nothing can
    name "CC_CREATE" without saying which.
  * A command of the RS2 634 client that is not OldSchool's command at the same
    id is RS2_<what it does>: RS2_CC_GETPARAM, RS2_WORLDLIST_SPECIFIC. The
    prefix names the client the command belongs to; the rest names the command.
    Where the 634 deob leaves the command unidentified, the name says what is
    known of it (RS2_GETINT_A pushes an int nobody has identified).
  * The jit's instructions (the section after these, CS2_OP_JIT_FIRST ..) are
    named by what they do; see jit_instructions.py.

The canonical order has three ranges:

  * GENERAL, [0, CS2_OP_FAST_BEGIN): every instruction a loaded script can
    hold that its handler runs. The OldSchool wire order, so each dispatch
    group of the reference client (opcode_groups.py) is one contiguous range
    of its GENERAL instructions, named CS2_OPS_<GROUP>_BEGIN .. _END in the
    generated header (a group's FAST instructions are in the FAST range). A
    versioned family takes its base command's place. The RS2 634 section
    follows, then UNDEFINED_WIRE_ID;
  * FAST, [CS2_OP_FAST_BEGIN, CS2_OP_PLAIN_COUNT): the instructions the
    interpreter's loop runs itself (fast_instructions.py), in wire order;
  * JIT, [CS2_OP_JIT_FIRST == CS2_OP_PLAIN_COUNT, CS2_OP_COUNT): what only
    the loader writes into the array the loop runs (jit_instructions.py).

FAST and JIT are adjacent so that the loop's switch, whose cases are exactly
those two ranges and whose default is GENERAL, compiles to one bounds test and
one table jump. With FAST first and JIT last, clang built two tables behind
two tests (GENERAL between them), whether GENERAL was the default, a case
range or 1,345 case labels (2026-11-25, Apple clang 17 arm64 and x86-64,
emcc wasm32).
"""

from __future__ import annotations

from dataclasses import dataclass, field
import hashlib

from fast_instructions import FAST
from opcode_groups import OPCODE_GROUPS, group_for_opcode


# OldSchool commands whose stack shape changed between OldSchool eras. The wire
# id stays; the dialect picks the version. Index 0 is V1.
VERSIONED: dict[int, tuple[str, ...]] = {
    # Rev 230 added the is_nested flag (script 3953 gains the push at 230).
    100: ("CC_CREATE_V1", "CC_CREATE_V2"),
    # Through rev 230 arrays are numbered and shared by every frame of a run;
    # from 231 an array is a handle in a string local of the frame that defined
    # or received it (script 2255 sorts array 0 recursively with no array
    # argument at 230 and passes it as a string argument at 231).
    44: ("DEFINE_ARRAY_V1", "DEFINE_ARRAY_V2"),
    45: ("PUSH_ARRAY_INT_V1", "PUSH_ARRAY_INT_V2"),
    46: ("POP_ARRAY_INT_V1", "POP_ARRAY_INT_V2"),
    # Rev 243 gave the mobile string keyboard a third argument: script 1838
    # pushes a constant int after the text and the limit it passed at 242.
    6522: ("MOBILE_KEYBOARDSHOWSTRING_V1", "MOBILE_KEYBOARDSHOWSTRING_V2"),
    # The launch client (rev 1, ScriptRunner.executeScript) has no layout
    # modes: position and size are two absolute ints (V1); later revisions
    # push the x/y (w/h) modes after them (V2).
    1000: ("CC_SETPOSITION_V1", "CC_SETPOSITION_V2"),
    1001: ("CC_SETSIZE_V1", "CC_SETSIZE_V2"),
    2000: ("IF_SETPOSITION_V1", "IF_SETPOSITION_V2"),
    2001: ("IF_SETSIZE_V1", "IF_SETSIZE_V2"),
    # Rev 1's sound_song is the song id alone; later ones add the fades.
    3201: ("SOUND_SONG_V1", "SOUND_SONG_V2"),
    # Rev 1's friend and ignore lists know no previous name: one string.
    3601: ("FRIEND_GETNAME_V1", "FRIEND_GETNAME_V2"),
    3622: ("IGNORE_GETNAME_V1", "IGNORE_GETNAME_V2"),
    # Rev 1's public chat is the line alone (the client reads "::" and the
    # colour/effect prefixes off it); later ones pass the chat type too.
    5008: ("CHAT_SENDPUBLIC_V1", "CHAT_SENDPUBLIC_V2"),
    # Rev 1's history length is the count of lines ever added (the chatbox
    # keeps it in a varc to notice a new line); later ones count one type.
    5017: ("CHAT_GETHISTORYLENGTH_V1", "CHAT_GETHISTORYLENGTH_V2"),
}

# The families only the launch client (rev 1) runs at V1: every other dialect
# runs their V2, the command each of those dialects had before rev 1 was told
# apart (so their tables are what they were).
OSRS1_FAMILIES: frozenset[int] = frozenset({1000, 1001, 2000, 2001, 3201, 3601, 3622, 5008, 5017})

# Which version of each VERSIONED family the OldSchool dialect of revs 231-242
# (`osrs`) runs: the meaning the rev-239 client's command catalogue describes,
# which gen_opcode_stack.py checks the hand-written signatures against. Not
# always the newest: 6522's second version is 243's.
OSRS_VERSIONS: dict[int, int] = {
    100: 1, 44: 1, 45: 1, 46: 1, 6522: 0, **{wire: 1 for wire in OSRS1_FAMILIES}
}

# The RS2 634 client's commands whose wire id names a different command (or a
# command this VM does not implement for 634) than OldSchool's: wire id ->
# canonical name. Their stack signatures are the 634 client's (opcode_docs.py;
# docs/archive/2026-07/RS2_634_CLIENT_REFERENCES.md section 3.2); all but RS2_CC_GETPARAM are
# balanced stubs whose results are 0 or "".
RS2_634_COMMANDS: dict[int, str] = {
    202: "RS2_IF_REMOVEFROMGROUP",
    1122: "RS2_CC_SETGRAPHICFLAG",
    1311: "RS2_CC_SETANINT713",
    1613: "RS2_CC_GETPARAM",
    2122: "RS2_IF_SETGRAPHICFLAG",
    2314: "RS2_IF_SETANINT719",
    2703: "RS2_IF_GETDYNAMICCHILDCOUNT",
    3329: "RS2_GETABOOLEAN5233",
    3335: "RS2_GETLANGUAGE",
    3340: "RS2_GETABOOLEAN2329",
    3351: "RS2_GETMOUSEBUTTONS",
    3609: "RS2_FRIEND_TEST",
    3619: "RS2_FRIENDSCHAT_JOINCHAT",
    4124: "RS2_TOSTRING_GROUPED",
    4125: "RS2_STRINGWIDTH",
    5003: "RS2_FRIENDRECORD_GETTEXT_A",
    5004: "RS2_FRIENDRECORD_GETINT_A",
    5010: "RS2_FRIENDRECORD_GETTEXT_B",
    5011: "RS2_FRIENDRECORD_GETTEXT_C",
    5012: "RS2_FRIENDRECORD_GETINT_B",
    5019: "RS2_FRIENDRECORD_GETTEXT_D",
    5024: "RS2_FRIENDRECORD_GETINT_C",
    5056: "RS2_ARRAY_GETLENGTH",
    5102: "RS2_KEY_ISDOWN",
    5420: "RS2_GETINT_A",
    5424: "RS2_CHAT_SETSCROLLBARSKIN",
    5428: "RS2_GETINT_OF2_A",
    5504: "RS2_CAM_FORCEANGLE",
    5505: "RS2_CAM_GETANGLE_XA",
    5506: "RS2_CAM_GETANGLE_YA",
    5507: "RS2_CAM_ACTION_A",
    5508: "RS2_CAM_ACTION_B",
    5509: "RS2_CAM_ACTION_C",
    5510: "RS2_CAM_ACTION_D",
    5547: "RS2_GETINT_B",
    6506: "RS2_WORLDLIST_SPECIFIC",
    6510: "RS2_GETINT_C",
    6900: "RS2_GETINT_D",
}

# RS2 634 wire ids that spell an OldSchool command under another number.
RS2_634_RENUMBERED: dict[int, str] = {
    51: "SWITCH",  # OldSchool moved SWITCH to 60 and reused 51 for PUSH_VARC_LONG
    4500: "STRUCT_PARAM",  # OldSchool 6516; same stack shape
}

# Handler kind of each RS2 634 command (cs2_opcode_meta.c); VM for the stubs.
RS2_634_HOST_COMMANDS: frozenset[str] = frozenset({"RS2_CC_GETPARAM"})

# The group the RS2 634 section belongs to (opcode_groups.CANONICAL_ONLY_GROUPS).
RS2_634_GROUP = "RS2_634"

# The OldSchool launch client's (rev 1, 16 Feb 2013) commands at wire ids where
# later OldSchool clients spell another command: wire id -> canonical name. The
# 2007-era chat history is one flat list of the last 100 lines, read by line
# (0 newest) across every type (Client.chatText/chatType/chatUsername/
# chatScreenName); the later commands at these ids read a per-type ring or send
# clan chat. Their stack signatures are the launch client's (opcode_docs.py).
OSRS1_COMMANDS: dict[int, str] = {
    5003: "OSRS1_CHAT_GETHISTORYTEXT",
    5004: "OSRS1_CHAT_GETHISTORYTYPE",
    5010: "OSRS1_CHAT_GETHISTORYNAME",
    5011: "OSRS1_CHAT_GETHISTORYCHANNEL",
}

# The group the OSRS1 section belongs to (opcode_groups.CANONICAL_ONLY_GROUPS).
OSRS1_GROUP = "OSRS1"

# Every wire id the launch client's ScriptRunner.executeScript implements
# (/home deob: src_osrs1_lostcity jagex3/client/ScriptRunner.java); an id it
# does not name throws IllegalStateException there, so the dialect leaves it
# undefined. 312 ids: the VM core without SWITCH, longs or 49/50; CC/IF
# setters, getters and hooks of the 1000..2999 ranges; and the commands to 5017.
_OSRS1_CC_SETTERS = (
    1000, 1001, 1003,
    *range(1100, 1121),
    1200, 1201, 1202,
    *range(1300, 1308),
)
_OSRS1_HOOKS = (*range(1400, 1413), *range(1414, 1425))
OSRS1_WIRES: frozenset[int] = frozenset({
    0, 1, 2, 3, 6, 7, 8, 9, 10, 21, 25, 27, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40,
    42, 43, 44, 45, 46, 47, 48,
    100, 101, 102, 200,
    *_OSRS1_CC_SETTERS, *(w + 1000 for w in _OSRS1_CC_SETTERS),
    *_OSRS1_HOOKS, *(w + 1000 for w in _OSRS1_HOOKS),
    *range(1500, 1506), *range(1600, 1609), 1700, 1701, 1702, 1800, 1801, 1802,
    *range(2500, 2506), *range(2600, 2609), 2700, 2701, 2702, 2800, 2801, 2802,
    3100, 3101, *range(3103, 3110),
    3200, 3201, 3202,
    *range(3300, 3319), 3321, 3322, 3323,
    3400, 3408,
    *range(3600, 3610), *range(3611, 3626),
    *range(4000, 4016),
    *range(4100, 4121),
    *range(4200, 4208),
    5000, 5001, 5002, 5003, 5004, 5005, 5008, 5009, 5010, 5011, 5015, 5016, 5017,
})

# What a wire id the script's dialect does not define becomes at load: one
# instruction, after the RS2 634 section, which no dialect maps to. The wire id
# is kept beside the script (CS2VM2_Script.undefined_wires); run, the
# instruction takes the path an instruction with no stack signature takes,
# naming that wire id. A script that holds one on a path it never takes loads
# and runs. The jit never fuses it.
UNDEFINED_WIRE_ID = "UNDEFINED_WIRE_ID"
UNDEFINED_GROUP = "UNDEFINED"


@dataclass(frozen=True)
class Instruction:
    """One canonical instruction."""

    name: str
    # The OldSchool wire id this instruction is (or is a version of); for an
    # RS2 634 command, the 634 wire id. None for a jit instruction and for
    # UNDEFINED_WIRE_ID.
    wire: int | None
    # opcode_groups enum name.
    group: str
    # The opcode_docs key its comment comes from.
    doc_name: str
    # The OldSchool wire command this is a version of (VERSIONED), else None.
    version_of: str | None = None
    # True for the RS2 634 section.
    rs2: bool = False
    # True for the OSRS1 section (OSRS1_COMMANDS).
    osrs1: bool = False
    # True for a FAST instruction (fast_instructions.py).
    fast: bool = False
    # A JIT instruction's one-line description (jit_instructions.py).
    summary: str | None = None

    @property
    def own_section(self) -> bool:
        """An RS2 634 or OSRS1 command: an instruction of its own beside the
        OldSchool command its wire id names in the native dialect, never the
        row that wire id keys."""
        return self.rs2 or self.osrs1


@dataclass(frozen=True)
class Dialect:
    """One era's wire ids -> canonical instruction names."""

    enum_name: str  # CS2VM2_DIALECT_<enum_name>
    name: str  # stable short name (the jit's dialect tag hashes it)
    summary: str
    wire_to_name: dict[int, str] = field(hash=False, compare=False)
    # For a canonical instruction two wire ids reach, the one prints use.
    preferred_wire: dict[str, int] = field(hash=False, compare=False)


def build_instructions(entries: list[tuple[str, int]]) -> list[Instruction]:
    """The canonical instruction list, in canonical order (see module doc)."""

    general: list[Instruction] = []
    seen: set[str] = set()
    for name, wire in sorted(((n, v) for n, v in entries if v >= 0), key=lambda e: e[1]):
        group = group_for_opcode(wire)
        if group is None:
            raise ValueError(f"wire {wire} ({name}) has no dispatch group")
        if wire in VERSIONED:
            for version in VERSIONED[wire]:
                general.append(Instruction(version, wire, group.enum_name, version, version_of=name))
        else:
            general.append(Instruction(name, wire, group.enum_name, name, fast=name in FAST))
    for wire, name in sorted(RS2_634_COMMANDS.items()):
        general.append(Instruction(name, wire, RS2_634_GROUP, name, rs2=True))
    for wire, name in sorted(OSRS1_COMMANDS.items()):
        general.append(Instruction(name, wire, OSRS1_GROUP, name, osrs1=True))
    general.append(Instruction(UNDEFINED_WIRE_ID, None, UNDEFINED_GROUP, UNDEFINED_WIRE_ID))
    missing = sorted(FAST - {ins.name for ins in general if ins.fast})
    if missing:
        raise ValueError(f"FAST names no unversioned OldSchool command: {missing}")
    out = [ins for ins in general if not ins.fast] + [ins for ins in general if ins.fast]
    for ins in out:
        if ins.name in seen:
            raise ValueError(f"canonical instruction {ins.name} is named twice")
        seen.add(ins.name)
    return out


def build_dialects(entries: list[tuple[str, int]]) -> list[Dialect]:
    """Every dialect CS2_DialectForCache can return, each a full wire table."""

    names_by_wire = {wire: name for name, wire in entries if wire >= 0}

    def base(versions: dict[int, int]) -> dict[int, str]:
        table: dict[int, str] = {}
        for wire, name in names_by_wire.items():
            if wire in VERSIONED:
                table[wire] = VERSIONED[wire][versions[wire]]
            else:
                table[wire] = name
        return table

    arrays_v1 = {44: 0, 45: 0, 46: 0}
    arrays_v2 = {44: 1, 45: 1, 46: 1}

    keyboard_v1 = {6522: 0}
    keyboard_v2 = {6522: 1}

    later = {wire: 1 for wire in OSRS1_FAMILIES}
    launch = {wire: 0 for wire in OSRS1_FAMILIES}

    osrs243 = base({100: 1, **arrays_v2, **keyboard_v2, **later})
    osrs = base(OSRS_VERSIONS)
    osrs230 = base({100: 1, **arrays_v1, **keyboard_v1, **later})
    osrs229 = base({100: 0, **arrays_v1, **keyboard_v1, **later})
    rs2 = base({100: 0, **arrays_v2, **keyboard_v1, **later})
    # The launch client: only the ids it implements, CC_CREATE_V1, numbered
    # arrays, the V1 of every launch family, and its own chat history reads.
    missing = sorted(OSRS1_WIRES - set(names_by_wire))
    if missing:
        raise ValueError(f"OSRS1 wire ids no OldSchool command names: {missing}")
    launch_all = base({100: 0, **arrays_v1, **keyboard_v1, **launch})
    osrs1 = {wire: launch_all[wire] for wire in OSRS1_WIRES}
    osrs1.update(OSRS1_COMMANDS)
    rs2_preferred: dict[str, int] = {}
    for wire, name in RS2_634_RENUMBERED.items():
        rs2[wire] = name
        rs2_preferred[name] = wire
    for wire, name in RS2_634_COMMANDS.items():
        rs2[wire] = name

    return [
        Dialect("OSRS_243", "osrs243",
                "OldSchool from rev 243: as osrs, and MOBILE_KEYBOARDSHOWSTRING_V2", osrs243, {}),
        Dialect("OSRS", "osrs", "OldSchool revs 231-242: CC_CREATE_V2, handle arrays (V2)", osrs, {}),
        Dialect("OSRS_230", "osrs230", "OldSchool rev 230: CC_CREATE_V2, numbered arrays (V1)", osrs230, {}),
        Dialect("OSRS_229", "osrs229", "OldSchool through rev 229: CC_CREATE_V1, numbered arrays (V1)", osrs229, {}),
        Dialect(
            "OSRS_1",
            "osrs1",
            "OldSchool rev 1 (the 2013 launch client): only the ids its ScriptRunner implements, CC_CREATE_V1, "
            "numbered arrays (V1), the launch families' V1 and the OSRS1_ chat history reads",
            osrs1,
            {},
        ),
        Dialect(
            "RS2_634",
            "rs2_634",
            "RS2 on dat2, verified against the 634 client: CC_CREATE_V1, handle arrays (V2), "
            "two renumbered commands and the RS2_ section",
            rs2,
            rs2_preferred,
        ),
    ]


def canonical_to_wire(dialect: Dialect) -> dict[str, int]:
    """Canonical instruction name -> the wire id prints use, for `dialect`."""

    out: dict[str, int] = {}
    for wire, name in sorted(dialect.wire_to_name.items()):
        out.setdefault(name, wire)
    out.update(dialect.preferred_wire)
    return out


def build_jit_instructions(plain: list[Instruction]) -> list[Instruction]:
    """The JIT section, in its frozen order (jit_instructions.py)."""

    import jit_instructions

    jit_instructions.validate({ins.name for ins in plain})
    return [Instruction(name, None, "JIT", name, summary=summary) for name, summary in jit_instructions.JIT_INSTRUCTIONS]


def numbering_hash(instructions: list[Instruction]) -> int:
    """32 bits naming this exact numbering: every instruction's name in order.

    The jit's blobs hold canonical instructions, so a numbering change is a
    format change; the dialect tag folds this in (cs2vm2_jit.c)."""

    digest = hashlib.sha256("\n".join(i.name for i in instructions).encode()).digest()
    return int.from_bytes(digest[:4], "little")


def validate(instructions: list[Instruction], dialects: list[Dialect]) -> None:
    names = {i.name for i in instructions}
    for dialect in dialects:
        missing = sorted({n for n in dialect.wire_to_name.values() if n not in names})
        if missing:
            raise ValueError(f"dialect {dialect.name} maps to unknown instructions: {missing}")
        if any(w < 0 or w > 0xFFFF for w in dialect.wire_to_name):
            raise ValueError(f"dialect {dialect.name} has a wire id outside u16")
    # Every instruction is reachable from some dialect (the jit's are not wire
    # instructions and are not in this list; UNDEFINED_WIRE_ID is what the wire
    # ids no table defines become, and no table may name it).
    reached = {n for d in dialects for n in d.wire_to_name.values()}
    if UNDEFINED_WIRE_ID in reached:
        raise ValueError(f"a dialect maps a wire id to {UNDEFINED_WIRE_ID}")
    unreached = sorted(names - reached - {UNDEFINED_WIRE_ID})
    if unreached:
        raise ValueError(f"canonical instructions no dialect reaches: {unreached}")
    groups = {g.enum_name for g in OPCODE_GROUPS}
    for ins in instructions:
        if ins.group not in groups and ins.group not in (RS2_634_GROUP, OSRS1_GROUP, UNDEFINED_GROUP):
            raise ValueError(f"{ins.name}: unknown group {ins.group}")
