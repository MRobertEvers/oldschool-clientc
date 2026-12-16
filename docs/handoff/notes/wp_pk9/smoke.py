# smoke.py: each moved reader on today's tree (~/mi-pk9): how many records it read.
import os, sys, importlib, io, contextlib, traceback, runpy
R = os.path.expanduser("~/mi-pk9"); os.chdir(R)
sys.path.insert(0, R + "/tools")
C = R + "/OSRS-Content/osrs-content"
def t(name, fn):
    try:
        out = fn()
        print("%-34s ok   %s" % (name, out))
    except SystemExit as e:
        print("%-34s EXIT %s" % (name, e))
    except Exception as e:
        print("%-34s FAIL %s: %s" % (name, type(e).__name__, str(e)[:150]))
def mod(path):
    d, f = os.path.split(path)
    sys.path.insert(0, os.path.join(R, d))
    return importlib.import_module(f[:-3])
t("cache_find", lambda: len(mod("tools/cache_find.py").search("npc", "Vorkath")))
t("charged_items_scan", lambda: len(mod("tools/charged_items_scan.py").parse_all_obj(C)[0]))
t("check_farming_crop_states", lambda: runpy.run_path("tools/check_farming_crop_states.py", run_name="__main__") and 0)
t("hitsplat_sheet(revision_text)", lambda: mod("tools/config_text.py").revision_text(C, "osrs243", "hitsplat").count("\n["))
t("door_audit.revision_blocks", lambda: len(mod("tools/door_audit.py").revision_blocks(C)))
t("raid_report.read_protection_bits", lambda: mod("tools/raid_gate/raid_report.py").read_protection_bits())
t("resolve_special_fx seq", lambda: len(mod("tools/resolve_special_fx.py").load_cache_names("seq")) if hasattr(mod("tools/resolve_special_fx.py"), "load_cache_names") else "n/a")
t("rsprox_scythe.npc_sizes", lambda: sum(1 for v in mod("tools/rsprox_scythe.py").npc_sizes().values() if v[1]))
t("wiki_droptable.death_drop_index", lambda: len(mod("tools/wiki_droptable.py").death_drop_index()))
t("world_interaction_scan.load_cache", lambda: {k: len(v) for k, v in mod("tools/world_interaction_scan.py").load_cache().items()})
t("toa_cache_dump.records(npc)", lambda: len(mod("tools/toa_cache_dump.py").records("npc")))
t("waves cache_dump.records(npc)", lambda: len(mod("tools/waves_gate/cache_dump.py").records(__import__("pathlib").Path(C), "npc")))
t("helper_coverage index", lambda: (mod("tools/quest_gate/helper_coverage.py").content_index() and len(mod("tools/quest_gate/helper_coverage.py").SYMBOLS)) if hasattr(mod("tools/quest_gate/helper_coverage.py"), "content_index") else "n/a")
t("npc_reach_audit.load_npc_configs", lambda: len(mod("tools/quest_gate/npc_reach_audit.py").load_npc_configs(C)))
t("op_coverage.load(loc)", lambda: len(mod("tools/rsprox/op_coverage.py").load("loc")[0]))
t("content_asset_inventory.cache_tokens", lambda: len(mod("tools/rsprox/content_asset_inventory.py").cache_tokens(C)))
t("multinpc_stance_audit.load_npcs", lambda: len(mod("tools/rsprox/multinpc_stance_audit.py").load_npcs(None, {"man", "vorkath"})))
t("rsprox_hit_causes.npc_sizes", lambda: len(mod("tools/rsprox/rsprox_hit_causes.py").npc_sizes()))
t("rsprox_npc_types.cache_symbols", lambda: len(mod("tools/rsprox/rsprox_npc_types.py").cache_symbols(C)))
t("wirelog_tells.load_varbits", lambda: len(mod("tools/rsprox/wirelog_tells.py").load_varbits()))
t("colo_ours.varbits_of", lambda: len(mod("tools/rsprox/colosseum/colo_ours.py").varbits_of(0)))
t("seq_frame_sounds(import)", lambda: mod("tools/raid_gate/seq_frame_sounds.py").SEQ)
t("cs2_varp_audit.carrier_counts", lambda: len(mod("tools/cs2_varp_audit.py").carrier_counts()))
t("port_droptables npc categories", lambda: len(mod("tools/port_droptables_check.py").load_npc_categories(C)))
t("gen_shop_scripts.load_inv_sizes", lambda: len(mod("tools/gen_shop_scripts.py").load_inv_sizes()))
t("bank_import.read_configs", lambda: len(mod("tools/bank_import.py").read_configs(C)))
