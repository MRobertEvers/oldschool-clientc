#!/usr/bin/env python3
"""Structural regression for the bounded feature-gated familiar runtime."""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

import config_text
from summoning_script_sources import (
    EXPECTED_MODULES,
    declaration_owners,
    definition,
    read_all,
    read_module,
    script_dir,
    script_paths,
)


REPO = Path(__file__).resolve().parents[1]


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", type=Path, default=REPO / "OSRS-Content/osrs-content")
    parser.add_argument("--off", type=Path)
    parser.add_argument("--on", type=Path)
    args = parser.parse_args()
    if args.off is None:
        args.off = args.tree / "server/scripts/build"
    if args.on is None:
        args.on = args.tree / "server/scripts/build_summoning"

    errors: list[str] = []
    checked = 0

    def expect(condition: bool, message: str) -> None:
        nonlocal checked
        checked += 1
        if not condition:
            errors.append(message)

    lane = args.tree / "server/scripts/ported_scape2009_summoning"
    scripts = script_dir(args.tree)
    paths = script_paths(scripts)
    source = read_all(scripts)
    expect(
        {path.name for path in scripts.glob("*.rs2")} == EXPECTED_MODULES,
        "Summoning top-level server-script module layout drifted",
    )
    familiar_paths = sorted((scripts / "familiars").glob("summoning_familiar_*.rs2"))
    expect(
        len(familiar_paths) == 78,
        f"Summoning familiar module layout has {len(familiar_paths)} files, expected 78",
    )
    expect(
        all(
            len(re.findall(r"^\[proc,summoning_[a-z0-9_]+_special\]", path.read_text(), re.MULTILINE))
            == 1
            for path in familiar_paths
        ),
        "each familiar module must own exactly one special-move handler",
    )
    familiar_handlers = {
        match.group(1)
        for path in familiar_paths
        for match in re.finditer(
            r"^\[proc,(summoning_[a-z0-9_]+_special)\]", path.read_text(), re.MULTILINE
        )
    }
    immediate_dispatch = read_module(scripts, "summoning_special_immediate.rs2")
    targeted_dispatch = read_module(scripts, "summoning_special_targeted.rs2")
    dispatched_handlers = set(
        re.findall(r"return\(~(summoning_[a-z0-9_]+_special)\(", immediate_dispatch + targeted_dispatch)
    )
    expect(
        len(familiar_handlers) == 78 and familiar_handlers == dispatched_handlers,
        "the 78 familiar-owned special handlers and central dispatch routes differ",
    )
    expect(
        "npc_anim(" not in immediate_dispatch
        and "npc_damage(" not in immediate_dispatch
        and "npc_anim(" not in definition(scripts, "proc,summoning_familiar_special_target_execute")
        and "npc_damage(" not in definition(scripts, "proc,summoning_familiar_special_target_execute"),
        "familiar-specific special behavior leaked back into a central dispatcher",
    )
    owners = declaration_owners(scripts)
    duplicate_headers = sorted(name for name, paths in owners.items() if len(paths) != 1)
    expect(not duplicate_headers, f"Summoning declarations have multiple owners: {duplicate_headers}")
    familiar_combat_hooks = {
        "summoning_honey_badger_charged_attack_tick": "summoning_familiar_honey_badger.rs2",
        "summoning_iron_titan_normal_combat_tick": "summoning_familiar_iron_titan.rs2",
        "summoning_spirit_graahk_normal_combat_tick": "summoning_familiar_spirit_graahk.rs2",
        "summoning_spirit_scorpion_qualifying_weapon": "summoning_familiar_spirit_scorpion.rs2",
        "summoning_spirit_scorpion_adjust_ranged_battle": "summoning_familiar_spirit_scorpion.rs2",
        "summoning_steel_titan_normal_combat_tick": "summoning_familiar_steel_titan.rs2",
        "summoning_talon_beast_normal_combat_tick": "summoning_familiar_talon_beast.rs2",
    }
    expect(
        all(
            len(owners.get(f"proc,{proc}", [])) == 1
            and owners[f"proc,{proc}"][0].name == filename
            for proc, filename in familiar_combat_hooks.items()
        ),
        "a familiar-specific combat hook is not owned by that familiar's module",
    )
    expect(len(owners) >= 100, "too few callable entry points were inspected")
    # Helpers are only reachable through gated runtime entries, so test actual
    # trigger headers rather than requiring an artificial gate on pure typed
    # selector procedures.
    gated_prefixes = (
        "opheld", "opnpc", "oploc", "opplayer", "opobj", "if_", "timer", "debugproc"
    )
    for path in paths:
        module_source = path.read_text(encoding="utf-8")
        headers = list(re.finditer(r"^\[([^\]]+)\](?:\([^\n]*)?\n", module_source, re.MULTILINE))
        for index, header in enumerate(headers):
            name = header.group(1)
            if not name.startswith(gated_prefixes):
                continue
            body_start = header.end()
            body_end = headers[index + 1].start() if index + 1 < len(headers) else len(module_source)
            body = module_source[body_start:body_end]
            # Phase 7 extends the build-wide gate with a permanent account unlock.
            # The transition-only hooks retain the build gate so a feature-off
            # server cannot mint an unlocked save.
            gate = r"\s*if \(~summoning_account_enabled = false\)"
            if name in (
                "debugproc,summoning_unlock",
                "debugproc,summoning_lock",
                "debugproc,summoning_wolf_whistle_complete",
                "oploc3,summoning_obelisk",
            ):
                gate = r"\s*if \(\^summoning_enabled = 0\)"
            expect(
                re.match(gate, body) is not None,
                f"entry point lacks a top feature gate: [{name}] in {path.name}",
            )

    for token in (
        "[opheld4,summoning_spirit_wolf_pouch]",
        "[opheld4,summoning_cohort_dreadfowl_dreadfowl_pouch]",
        "~summoning_familiar_summon(^summoning_familiar_spirit_wolf, $consume);",
        "~summoning_familiar_summon(^summoning_familiar_dreadfowl, $consume);",
        "def_npc $npc = ~summoning_familiar_npc($type);",
        "npc_add(movecoord(coord, 1, 0, 0), $npc, 0);",
        "npc_setowner;",
        "npc_setmode(playerfollow);",
        "[timer,summoning_tick]",
        "npc_findowned",
        "npc_tele(",
        "npc_del;",
        "[debugproc,summoning_expire]",
        "~summoning_on_death;",
    ):
        haystack = source
        if token == "~summoning_on_death;":
            haystack = (args.tree / "server/scripts/player/death.rs2").read_text(encoding="utf-8")
        expect(token in haystack, f"missing gameplay contract: {token}")

    # Every staged pouch exposes Summon through interface operation four; a
    # mismatched or absent server trigger falls through to the default message.
    pouch_configs = sorted(
        (args.tree / "ported/scape2009_summoning/configs").glob("summoning_cohort_*.obj")
    )
    summon_pouches = [
        header
        for path in pouch_configs
        for header in re.findall(r"^\[([^]]+)\](?:(?!^\[).)*^ifop4=Summon$", config_text.read_text(path, encoding="utf-8"), re.MULTILINE | re.DOTALL)
    ]
    unbound = [pouch for pouch in summon_pouches if f"[opheld4,{pouch}]" not in source]
    expect(not unbound, f"Summon has no opheld4 handler for: {', '.join(unbound)}")

    for rel, token in (
        ("server/scripts/player/login.rs2", "~summoning_login;"),
        ("server/scripts/player/logout.rs2", "~summoning_logout;"),
        ("server/scripts/player/death.rs2", "~summoning_on_death;"),
    ):
        expect(token in (args.tree / rel).read_text(encoding="utf-8"), f"missing lifecycle hook {token}")

    varps = config_text.read_text(lane / "configs/summoning.varp", encoding="utf-8")
    persisted = set(
        re.findall(
            r"^\[(varp_(?:torirs_)?summoning_familiar_[^\]]+)\]\n(?:[^\n]*\n)*?scope=perm$",
            varps,
            re.MULTILINE,
        )
    )
    familiar_persisted = {
            "varp_torirs_summoning_familiar_active",
            "varp_torirs_summoning_familiar_type",
            "varp_torirs_summoning_familiar_ticks",
            "varp_torirs_summoning_familiar_special",
            "varp_torirs_summoning_familiar_special_clock",
            "varp_torirs_summoning_familiar_point_accumulator",
        }
    expect(
        persisted == familiar_persisted,
        "familiar state is not the six-field persisted type/timer contract",
    )
    expect(
        re.search(r"^\[varp_torirs_summoning_unlocked\]\n(?:[^\n]*\n)*?scope=perm$", varps, re.MULTILINE)
        is not None,
        "per-account Summoning unlock is not permanent",
    )
    for token in (
        "[proc,summoning_wolf_whistle_complete]",
        "stat_advance(summoning, ^summoning_wolf_whistle_xp);",
        "inv_add(inv, summoning_wolf_whistle_gold_charm, ^summoning_wolf_whistle_gold_charms);",
        "if (%varp_torirs_summoning_unlocked = 1) return;",
        "[oploc3,summoning_obelisk]",
        "~summoning_wolf_whistle_complete;",
    ):
        expect(token in source, f"Wolf Whistle reward contract missing: {token}")
    expect(
        all(
            re.search(rf"^\[{re.escape(name)}\]\n(?:[^\n]*\n)*?transmit=no$", varps, re.MULTILINE)
            for name in persisted
        ),
        "persisted familiar state leaks server-only varps",
    )

    client_obj = config_text.read_text(
        args.tree / "ported/scape2009_summoning/configs/summoning_cohort_spirit_wolf.obj",
        encoding="utf-8"
    )
    wolf_ledger = (args.tree / "port/summoning_wolf_whistle_530.map").read_text(
        encoding="utf-8"
    )
    # The lane's obj name table: the charm is client-visible, so it is pinned.
    wolf_obj_names = (args.tree / "ported/scape2009_summoning/pack/obj.names").read_text(
        encoding="utf-8"
    )
    client_npc = config_text.read_text(
        args.tree / "ported/scape2009_summoning/configs/summoning_cohort_spirit_wolf.npc",
        encoding="utf-8"
    )
    dread_obj = config_text.read_text(
        args.tree / "ported/scape2009_summoning/configs/summoning_cohort_dreadfowl.obj",
        encoding="utf-8")
    dread_npc = config_text.read_text(
        args.tree / "ported/scape2009_summoning/configs/summoning_cohort_dreadfowl.npc",
        encoding="utf-8")
    familiar_cs2 = (
        args.tree / "ported/scape2009_summoning/scripts/summoning_familiar_init.cs2"
    ).read_text(encoding="utf-8")
    sidebar_cs2 = (
        args.tree / "ported/scape2009_summoning/scripts/summoning_sidebar_layout.cs2"
    ).read_text(encoding="utf-8")
    wornitems_overlay = (
        args.tree
        / "ported/scape2009_summoning/interface_overlays/interfaces/wornitems.if"
    ).read_text(encoding="utf-8")
    interface_pack = (
        args.tree / "ported/scape2009_summoning/pack/3_interfaces.pack"
    ).read_text(encoding="utf-8")
    familiar_if = (
        args.tree / "ported/scape2009_summoning/interfaces/summoning_familiar.if"
    ).read_text(encoding="utf-8")
    constants = (lane / "configs/summoning.constant").read_text(encoding="utf-8")
    expect("ifop4=Summon" in client_obj, "Spirit wolf pouch does not expose its bound operation")
    obelisk = config_text.read_text(
        args.tree / "ported/scape2009_summoning/configs/summoning_cohort_spirit_wolf.loc",
        encoding="utf-8"
    )
    expect(
        "op3=Begin Wolf Whistle" in obelisk,
        "Wolf Whistle has no ordinary client-visible completion interaction",
    )
    expect(
        "obj\t12527\tquest_charm_gold\t40256\tsummoning_wolf_whistle_gold_charm\tminted\tunreviewed"
        in wolf_ledger
        and "40256=summoning_wolf_whistle_gold_charm" in wolf_obj_names.splitlines()
        and "[summoning_wolf_whistle_gold_charm]" in client_obj,
        "Wolf Whistle quest-copy charm closure is not isolated and pinned",
    )
    expect("op1=Interact" in client_npc, "Spirit wolf familiar interaction is absent")
    expect("ifop4=Summon" in dread_obj, "Dreadfowl pouch does not expose opheld4")
    expect("op5=Special" not in dread_npc, "Dreadfowl retained an unadmitted Special surface")
    expect(
        "[opnpc1,summoning_cohort_dreadfowl_dreadfowl]" in source
        and "[opnpc2,summoning_cohort_dreadfowl_dreadfowl]" in source,
        "Dreadfowl interact/dismiss handlers are absent",
    )
    # if_setanim follows the head bind: the familiar's own readyanim idles the
    # chathead. (This check formerly asserted its absence — see
    # `~summoning_familiar_ready_seq` for why a body sequence does pose these
    # heads.)
    expect(
        "~summoning_familiar_npc(%varp_torirs_summoning_familiar_type)" in source
        and "if_setnpchead(" in source
        and "if_setanim(summoning_familiar:model," in source
        and "if_settext(summoning_familiar:title, $name);" in source
        and "npc_20000" not in familiar_cs2,
        "sidebar head icon, idle or name is not selected by persisted familiar type",
    )
    expect(
        source.count("if_opensub(wornitems:universe, summoning_familiar, 1);") == 1
        and "if_closesub(wornitems:universe);" not in source
        and source.count("if_sethide(summoning_familiar:universe,") == 4,
        "sidebar switching must reuse one mounted familiar interface",
    )
    expect(
        "interface_969:" not in sidebar_cs2
        and sidebar_cs2.count("if_sethide(true, interface_387:") == 10
        and sidebar_cs2.count("if_sethide(false, interface_387:") == 10,
        "sidebar switch does not hide exactly the five Equipment-page controls",
    )
    expect(
        sidebar_cs2.count("if_setsize(25, 25") == 3
        and sidebar_cs2.count("if_setsize(33, 36") == 3,
        "redstone Summoning icon does not restore its compact size or Equipment geometry",
    )
    expect(
        "[summoning_entry]" in wornitems_overlay
        and "[summoning_entry_icon]" in wornitems_overlay
        and "op1=Call follower" not in wornitems_overlay
        and "[if_button1,wornitems:call_follower]" in source
        and "~summoning_call_familiar;" in source
        and "[if_button1,wornitems:summoning_entry]" in source,
        "Summoning entry replaced the native Call follower control",
    )
    expect(
        "387=wornitems" in interface_pack,
        "wornitems overlay is not admitted to the feature cache's interface pack",
    )
    expect(
        "noclickthrough=yes" in familiar_if,
        "familiar root does not block input from reaching the equipment page beneath it",
    )
    for token in (
        "^summoning_dreadfowl_level = 4",
        "^summoning_dreadfowl_cost = 1",
        "^summoning_dreadfowl_lifetime = 400",
        "^summoning_dreadfowl_drain_interval = 100",
        "%varp_torirs_summoning_familiar_point_accumulator >= $drain_interval",
        "%varp_torirs_summoning_familiar_ticks > 0",
    ):
        expect(token in constants or token in source, f"missing Dreadfowl timer contract: {token}")

    for label, directory, value in (("off", args.off, 0), ("on", args.on, 1)):
        dat = directory / "script.dat"
        idx = directory / "script.idx"
        expect(dat.is_file() and dat.stat().st_size > 0, f"{label} script.dat is absent")
        expect(idx.is_file() and idx.stat().st_size > 0, f"{label} script.idx is absent")
        staged = REPO / f"build/summoning-constants-{label}/ported_scape2009_summoning/configs/summoning_feature.constant"
        expect(
            staged.read_text(encoding="utf-8").rstrip().endswith(f"^summoning_enabled = {value}"),
            f"{label} constant has the wrong value",
        )
    expect(sha256(args.off / "script.dat") != sha256(args.on / "script.dat"), "flag did not change bytecode")

    for error in errors:
        print(f"test_summoning_phase3: error: {error}", file=sys.stderr)
    print(f"test_summoning_phase3: {checked} checks, {len(errors)} errors")
    return 1 if errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
