#!/usr/bin/env python3
"""Structural regression checks for quest encounters that implementation has begun."""

from __future__ import annotations

import csv
import json
import os
import re
import sys
from pathlib import Path

import config_text


ROOT = Path(__file__).resolve().parents[1]
CONTENT = ROOT / "OSRS-Content/osrs-content/server/scripts"
MANIFEST = ROOT / "docs/bosses/quest_combat_manifest.json"
DELRITH = CONTENT / "osrs243/quests/quest_demon/scripts/delrith.rs2"
DELRITH_NPC = CONTENT / "osrs243/quests/quest_demon/configs/quest_demon.npc"
DELRITH_VARP = CONTENT / "osrs243/quests/quest_demon/configs/quest_demon.varp"
ARIS = CONTENT / "osrs243/areas/area_varrock/scripts/aris.rs2"
WITCH_SCRIPT = CONTENT / "osrs243/quests/quest_ball/scripts/quest_ball_locs.rs2"
WITCH_NPC = CONTENT / "osrs243/quests/quest_ball/configs/witches_house.npc"
WITCH_VARP = CONTENT / "osrs243/quests/quest_ball/configs/quest_ball.varp"
ARENA = CONTENT / "osrs243/quests/quest_arena/scripts/arena_cutscenes.rs2"
ARENA_LOCS = CONTENT / "osrs243/quests/quest_arena/scripts/arena_locs.rs2"
ARENA_NPC = CONTENT / "osrs243/quests/quest_arena/configs/quest_arena.npc"
ARENA_SPAWN = CONTENT / "osrs243/quests/quest_arena/configs/quest_arena.spawn"
ARENA_WORLD_SPAWN = CONTENT / "osrs243/areas/world/configs/m40_49.spawn"
ARENA_LADY = CONTENT / "osrs243/quests/quest_arena/scripts/lady_servil.rs2"
ARENA_SAMMY = CONTENT / "osrs243/quests/quest_arena/scripts/sammy_servil.rs2"
HAZEEL_ALOMONE = CONTENT / "osrs243/quests/quest_hazeelcult/scripts/alomone.rs2"
HAZEEL_LOCS = CONTENT / "osrs243/quests/quest_hazeelcult/scripts/quest_hazeelcult_locs.rs2"
HAZEEL_CLIVET = CONTENT / "osrs243/quests/quest_hazeelcult/scripts/clivet.rs2"
HAZEEL_CERIL = CONTENT / "osrs243/quests/quest_hazeelcult/scripts/ceril_carnillean.rs2"
HAZEEL_CLAUS = CONTENT / "osrs243/quests/quest_hazeelcult/scripts/claus_the_chef.rs2"
HAZEEL_NPC = CONTENT / "osrs243/quests/quest_hazeelcult/configs/quest_hazeelcult.npc"
SOTN = CONTENT / "osrs243/quests/quest_secretsofthenorth/scripts/secretsofthenorth.rs2"
GRAND_DEMON = CONTENT / "osrs243/quests/quest_grandtree/scripts/grandtree_black_demon.rs2"
GRAND_GLOUGH = CONTENT / "osrs243/quests/quest_grandtree/scripts/glough.rs2"
GRAND_FOREMAN = CONTENT / "osrs243/quests/quest_grandtree/scripts/foreman.rs2"
GRAND_PILLARS = CONTENT / "osrs243/quests/quest_grandtree/scripts/grandtree_locs_chest.rs2"
GRAND_ROOTS = CONTENT / "osrs243/quests/quest_grandtree/scripts/grandtree_locs_roots.rs2"
GRAND_KING = CONTENT / "osrs243/quests/quest_grandtree/scripts/king_narnode.rs2"
GRAND_NPC = CONTENT / "osrs243/quests/quest_grandtree/configs/quest_grandtree.npc"
GRAND_VARP = CONTENT / "osrs243/quests/quest_grandtree/configs/quest_grandtree.varp"
UPASS = CONTENT / "osrs243/quests/quest_upass/scripts/upass_encounters.rs2"
UPASS_NPC = CONTENT / "osrs243/quests/quest_upass/configs/quest_upass.npc"
UPASS_CONSTANT = CONTENT / "osrs243/quests/quest_upass/configs/quest_upass.constant"
UPASS_JERRO = CONTENT / "osrs243/quests/quest_upass/scripts/sir_jerro.rs2"
UPASS_CARL = CONTENT / "osrs243/quests/quest_upass/scripts/sir_carl.rs2"
UPASS_HARRY = CONTENT / "osrs243/quests/quest_upass/scripts/sir_harry.rs2"
UPASS_DEMONS = CONTENT / "osrs243/quests/quest_upass/scripts/upass_demon_drops.rs2"
UPASS_KALRAG = CONTENT / "osrs243/quests/quest_upass/scripts/kalrag.rs2"
UPASS_DISCIPLE = CONTENT / "osrs243/quests/quest_upass/scripts/iban_disciple.rs2"
UPASS_CAGES = CONTENT / "osrs243/quests/quest_upass/scripts/upass_cages.rs2"
UPASS_TOMB = CONTENT / "osrs243/quests/quest_upass/scripts/upass_tomb.rs2"
UPASS_IBAN = CONTENT / "osrs243/quests/quest_upass/scripts/lord_iban.rs2"
UPASS_BLOODWELL = CONTENT / "osrs243/quests/quest_upass/scripts/upass_bloodwell.rs2"
UPASS_WELL = CONTENT / "osrs243/quests/quest_upass/scripts/upass_well.rs2"
UPASS_KOFTIK = CONTENT / "osrs243/quests/quest_upass/scripts/koftik.rs2"
UPASS_OBSTACLES = CONTENT / "osrs243/quests/quest_upass/scripts/upass_obstacles.rs2"
UPASS_WORLD_SPAWNS = (
    CONTENT / "osrs243/areas/world/configs/m37_151.spawn",
    CONTENT / "osrs243/areas/world/configs/m36_154.spawn",
    CONTENT / "osrs243/areas/world/configs/m33_71.spawn",
    CONTENT / "osrs243/areas/world/configs/m33_72.spawn",
)
OBS_GUARD = CONTENT / "osrs243/quests/quest_itgronigen/scripts/goblin_guard.rs2"
OBS_NPC = CONTENT / "osrs243/quests/quest_itgronigen/configs/quest_itgronigen.npc"
OBS_DUNGEON = CONTENT / "osrs243/quests/quest_itgronigen/scripts/observatory_dungeon.rs2"
OBS_PROFESSOR = CONTENT / "osrs243/quests/quest_itgronigen/scripts/observatory_professor.rs2"
OBS_GLASS = CONTENT / "osrs243/skill_crafting/scripts/glass/glass.rs2"
OBS_GENERIC_GOBLIN = CONTENT / "osrs243/drop_tables/scripts/goblin.rs2"
OBS_WORLD_SPAWN = CONTENT / "osrs243/areas/world/configs/m36_146.spawn"
TOURIST_CAPTAIN = CONTENT / "osrs243/quests/quest_desertrescue/scripts/mercenary_captain.rs2"
TOURIST_GATE = CONTENT / "osrs243/quests/quest_desertrescue/scripts/mining_camp_gate.rs2"
TOURIST_NPC = CONTENT / "osrs243/quests/quest_desertrescue/configs/desertrescue.npc"
TOURIST_VARP = CONTENT / "osrs243/quests/quest_desertrescue/configs/desertrescue.varp"
TOURIST_GENERIC_DROP = CONTENT / "osrs243/drop_tables/scripts/wiki_mercenary_captain.rs2"
WATCH_GORAD = CONTENT / "osrs243/quests/quest_itwatchtower/scripts/gorad.rs2"
WATCH_GREW = CONTENT / "osrs243/quests/quest_itwatchtower/scripts/grew.rs2"
WATCH_NPC = CONTENT / "osrs243/quests/quest_itwatchtower/configs/quest_itwatchtower.npc"
LEGENDS_NEZI = CONTENT / "osrs243/quests/quest_legends/scripts/nezikchened.rs2"
LEGENDS_NPC = CONTENT / "osrs243/quests/quest_legends/configs/quest_legends.npc"
LEGENDS_VARP = CONTENT / "osrs243/quests/quest_legends/configs/quest_legends.varp"
LEGENDS_VARS = CONTENT / "osrs243/quests/quest_legends/configs/quest_legends.vars"
LEGENDS_UNGADULU = CONTENT / "osrs243/quests/quest_legends/scripts/ungadulu.rs2"
LEGENDS_ECHNED = CONTENT / "osrs243/quests/quest_legends/scripts/echned_zekin.rs2"
LEGENDS_GUJUO = CONTENT / "osrs243/quests/quest_legends/scripts/gujuo.rs2"
LEGENDS_BOOK = CONTENT / "osrs243/quests/quest_legends/scripts/book_of_binding.rs2"
LEGENDS_BOULDER = CONTENT / "osrs243/quests/quest_legends/scripts/legends_boulder.rs2"
LEGENDS_YOMMI = CONTENT / "osrs243/quests/quest_legends/scripts/legends_yommi.rs2"
LEGENDS_QUEST = CONTENT / "osrs243/quests/quest_legends/scripts/quest_legends.rs2"
LEGENDS_HEROES = (
    CONTENT / "osrs243/quests/quest_legends/scripts/san_tojalon.rs2",
    CONTENT / "osrs243/quests/quest_legends/scripts/irvig_senay.rs2",
    CONTENT / "osrs243/quests/quest_legends/scripts/ranalph_devere.rs2",
)
PLAYER_RANGED = CONTENT / "osrs243/skill_combat/scripts/player/player_ranged.rs2"
CHOMPY_BIRD = CONTENT / "osrs243/quests/quest_chompybird/scripts/chompy_bird.rs2"
CHOMPY_BAIT = CONTENT / "osrs243/quests/quest_chompybird/scripts/bloated_toad.rs2"
CHOMPY_RANTZ = CONTENT / "osrs243/quests/quest_chompybird/scripts/rantz.rs2"
CHOMPY_RECIPE = CONTENT / "osrs243/quests/quest_chompybird/scripts/raw_chompy.rs2"
CHOMPY_NPC = CONTENT / "osrs243/quests/quest_chompybird/configs/quest_chompybird.npc"
CHOMPY_VARN = CONTENT / "osrs243/quests/quest_chompybird/configs/quest_chompybird.varn"
CHOMPY_ARROWS = CONTENT / "osrs243/skill_fletching/scripts/ogre_arrows.rs2"
CHOMPY_CHEST = CONTENT / "osrs243/quests/quest_chompybird/scripts/ogre_chest.rs2"
CHOMPY_TOAD = CONTENT / "osrs243/quests/quest_chompybird/scripts/swamp_toad.rs2"
CHOMPY_CAVES = CONTENT / "osrs243/quests/quest_chompybird/scripts/chompy_caves.rs2"
OSF_RELAY = CONTENT / "osrs243/quests/quest_onesmallfavour/scripts/onesmallfavour_relay.rs2"
OSF_PUZZLES = CONTENT / "osrs243/quests/quest_onesmallfavour/scripts/onesmallfavour_puzzles.rs2"
OSF_CONSTANT = CONTENT / "osrs243/quests/quest_onesmallfavour/configs/onesmallfavour.constant"
OSF_VARP = CONTENT / "osrs243/quests/quest_onesmallfavour/configs/onesmallfavour.varp"
OSF_NPC = CONTENT / "osrs243/quests/quest_onesmallfavour/configs/onesmallfavour.npc"
OSF_GENERATED_NPC = CONTENT / "osrs243/npc/configs/combat_stats.generated.npc"
OSF_DWARF_SPAWN = CONTENT / "osrs243/areas/world/configs/m46_153.spawn"
CONTACT_NPC = CONTENT / "osrs243/quests/quest_contact/configs/contact.npc"
CONTACT_SCARAB = CONTENT / "osrs243/quests/quest_contact/scripts/contact_scarab.rs2"
CONTACT_DUNGEON = CONTENT / "osrs243/quests/quest_contact/scripts/contact_dungeon.rs2"
EYEGLO_NPC = CONTENT / "osrs243/quests/quest_theeyesofglouphrie/configs/eyeglo.npc"
EYEGLO_QUEST = CONTENT / "osrs243/quests/quest_theeyesofglouphrie/scripts/eyeglo_quest.rs2"
SWANSONG_NPC = CONTENT / "osrs243/quests/quest_swansong/configs/swansong.npc"
DREAMMENTOR_NPC = CONTENT / "osrs243/quests/quest_dreammentor/configs/dreammentor.npc"
SHADOWSTORM_NPC = CONTENT / "osrs243/quests/quest_shadowstorm/configs/shadowstorm.npc"
SHADOWSTORM_CONSTANT = CONTENT / "osrs243/quests/quest_shadowstorm/configs/shadowstorm.constant"
SHADOWSTORM_RITUAL = CONTENT / "osrs243/quests/quest_shadowstorm/scripts/shadowstorm_fight.rs2"
BETWEENAROCK_NPC = CONTENT / "osrs243/quests/quest_betweenarock/configs/betweenarock.npc"
BETWEENAROCK_REALM = CONTENT / "osrs243/quests/quest_betweenarock/scripts/betweenarock_realm.rs2"
RUMDEAL_NPC = CONTENT / "osrs243/quests/quest_rumdeal/configs/rumdeal.npc"
RUMDEAL_COMBAT = CONTENT / "osrs243/quests/quest_rumdeal/scripts/deal_combat.rs2"
RUMDEAL_CONSTANT = CONTENT / "osrs243/quests/quest_rumdeal/configs/rumdeal.constant"
WANTED_NPC = CONTENT / "osrs243/quests/quest_wanted/configs/wanted.npc"
WANTED_HUNT = CONTENT / "osrs243/quests/quest_wanted/scripts/wanted_hunt.rs2"
SCORPION_STATS_NPC = CONTENT / "osrs243/npc/configs/combat_stats.generated.npc"
DREAMMENTOR_DREAM = CONTENT / "osrs243/quests/quest_dreammentor/scripts/dreammentor_dream.rs2"
ASCENT_NPC = CONTENT / "osrs243/quests/quest_ascentofarceuus/configs/ascentofarceuus.npc"
ASCENT_LOCS = CONTENT / "osrs243/quests/quest_ascentofarceuus/scripts/ascentofarceuus_locs.rs2"
SWANSONG_CONSTANT = CONTENT / "osrs243/quests/quest_swansong/configs/quest_swansong.constant"
SWANSONG_COLONY = CONTENT / "osrs243/quests/quest_swansong/scripts/swansong_colony.rs2"
SWANSONG_FINALE = CONTENT / "osrs243/quests/quest_swansong/scripts/swansong_finale.rs2"
TT_NPC = CONTENT / "osrs243/quests/quest_troubledtortugans/configs/troubledtortugans.npc"
TT_FIGHTS = CONTENT / "osrs243/quests/quest_troubledtortugans/scripts/troubledtortugans_fights.rs2"
TT_CORE = CONTENT / "osrs243/quests/quest_troubledtortugans/scripts/troubledtortugans.rs2"
SLICE_NPC = CONTENT / "osrs243/quests/quest_anothersliceofham/configs/slice.npc"
SLICE_HAMMAGE = CONTENT / "osrs243/quests/quest_anothersliceofham/scripts/slice_hammage.rs2"
MAG_NPC = CONTENT / "osrs243/quests/quest_meatandgreet/configs/meatandgreet.npc"
MAG_FIGHTS = CONTENT / "osrs243/quests/quest_meatandgreet/scripts/meatandgreet_fights.rs2"
MAG_NPCS = CONTENT / "osrs243/quests/quest_meatandgreet/scripts/meatandgreet_npcs.rs2"
PLAYER_HIT_FUNNEL = CONTENT / "osrs243/skill_combat/scripts/player/player_hit_npc_prepare.rs2"
ELEM1_CORE = CONTENT / "osrs243/quests/quest_elemental_workshop/scripts/quest_elemental_workshop.rs2"
ELEM1_BOOK = CONTENT / "osrs243/quests/quest_elemental_workshop/scripts/elemental_workshop_shield_book.rs2"
ELEM1_DROPS = CONTENT / "osrs243/quests/quest_elemental_workshop/scripts/elemental_drops.rs2"
ELEM1_NPC = CONTENT / "osrs243/quests/quest_elemental_workshop/configs/quest_elemental_workshop.npc"
ELEM_GATHER = CONTENT / "osrs243/quests/quest_elementalworkshopii/scripts/elem2_gather.rs2"
ELEM2_HELM = CONTENT / "osrs243/quests/quest_elementalworkshopii/scripts/elem2_helm.rs2"
ELEM2_REPAIR = CONTENT / "osrs243/quests/quest_elementalworkshopii/scripts/elem2_repair.rs2"
ELEM2_PRIMING = CONTENT / "osrs243/quests/quest_elementalworkshopii/scripts/elem2_priming.rs2"
ELEM2_SHARED = CONTENT / "osrs243/quests/quest_elementalworkshopii/scripts/elem2_shared.rs2"
NATURE_GHAST = CONTENT / "osrs243/quests/quest_druidspirit/scripts/ghast.rs2"
NATURE_NPC = CONTENT / "osrs243/quests/quest_druidspirit/configs/quest_druidspirit.npc"
NATURE_CORE = CONTENT / "osrs243/quests/quest_druidspirit/scripts/quest_druidspirit.rs2"
NATURE_FILLIMAN = CONTENT / "osrs243/quests/quest_druidspirit/scripts/filliman.rs2"
NATURE_DECAY = CONTENT / "osrs243/quests/quest_druidspirit/scripts/swamp_decay.rs2"
NATURE_GROTTO_SPAWN = CONTENT / "osrs243/areas/world/configs/m53_152.spawn"
PIP_GUARDIAN = CONTENT / "osrs243/quests/quest_priestperil/scripts/temple_guardian.rs2"
PIP_NPC = CONTENT / "osrs243/quests/quest_priestperil/configs/quest_priestperil.npc"
PIP_MONKS = CONTENT / "osrs243/quests/quest_priestperil/scripts/evil_monks.rs2"
PIP_MONUMENTS = CONTENT / "osrs243/quests/quest_priestperil/scripts/monuments.rs2"
PIP_WELL = CONTENT / "osrs243/quests/quest_priestperil/scripts/mausoleum_interactions.rs2"
PIP_DREZEL = CONTENT / "osrs243/quests/quest_priestperil/scripts/mausoleum_drezel.rs2"
PIP_TRAPPED_DREZEL = CONTENT / "osrs243/quests/quest_priestperil/scripts/trapped_drezel.rs2"
PIP_COFFIN = CONTENT / "osrs243/quests/quest_priestperil/scripts/vampire_coffin.rs2"
PIP_TEMPLE_DOORS = CONTENT / "osrs243/quests/quest_priestperil/scripts/temple_doors.rs2"
PIP_QUEST_SPAWN = CONTENT / "osrs243/quests/quest_priestperil/configs/quest_priestperil.spawn"
PIP_TRAPDOORS = CONTENT / "osrs243/general_use/scripts/trapdoors.rs2"
PIP_LADDERS = CONTENT / "osrs243/ladders_stairs/scripts/ladders.rs2"
PIP_GATES = CONTENT / "osrs243/areas/area_mausoleum/scripts/gates.rs2"
PIP_KING = CONTENT / "osrs243/areas/area_varrock/scripts/king_roald.rs2"
REG_ROUTE = CONTENT / "osrs243/quests/quest_regicide/scripts/regicide_route.rs2"
REG_TRAPS = CONTENT / "osrs243/quests/quest_regicide/scripts/regicide_traps.rs2"
REG_GUARD = CONTENT / "osrs243/quests/quest_regicide/scripts/regicide_tyras_guard.rs2"
REG_DROP = CONTENT / "osrs243/drop_tables/scripts/wiki_tyras_guard.rs2"
REG_BOMB = CONTENT / "osrs243/quests/quest_regicide/scripts/regicide_bombcraft.rs2"
REG_STILL = CONTENT / "osrs243/quests/quest_regicide/scripts/regicide_fractionalising_still.rs2"
REG_KING = CONTENT / "osrs243/areas/area_ardougne_east/scripts/king_lathas.rs2"
REG_SHARED_STILL = CONTENT / "osrs243/quests/quest_mourningsendparti/scripts/mend1_poison.rs2"
TBWT_CORE = CONTENT / "osrs243/quests/quest_tbwt/scripts/quest_tbwt.rs2"
TBWT_MONKEY = CONTENT / "osrs243/quests/quest_tbwt/scripts/tbwt_monkey.rs2"
TBWT_TAMAYU = CONTENT / "osrs243/quests/quest_tbwt/scripts/tbwt_tamayu.rs2"
TBWT_JOGRE = CONTENT / "osrs243/quests/quest_tbwt/scripts/tbwt_jogre_bones.rs2"
TBWT_SHAIKAHAN = CONTENT / "osrs243/quests/quest_tbwt/scripts/tbwt_shaikahan.rs2"
TBWT_GRIND = CONTENT / "osrs243/quests/quest_tbwt/configs/tbwt_grind.dbrow"
TBWT_NPC = CONTENT / "osrs243/quests/quest_tbwt/configs/tbwt_npcs.npc"
TBWT_COOKING = CONTENT / "osrs243/skill_cooking/scripts/cooking.rs2"
TBWT_COOKING_ROWS = CONTENT / "osrs243/skill_cooking/configs/cooking_generic.dbrow"
TBWT_FIREMAKING = CONTENT / "osrs243/skill_firemaking/scripts/firemaking.rs2"
TBWT_SUPERHEAT = CONTENT / "osrs243/skill_magic/scripts/spells/superheat.rs2"
TBWT_POISON = CONTENT / "osrs243/skill_combat/scripts/weapon_poison.rs2"
TBWT_TAMAYU_FINAL = CONTENT / "osrs243/areas/area_karamja/scripts/tbwt_tamayu_final.rs2"
TBWT_TIADECHE_FINAL = CONTENT / "osrs243/areas/area_karamja/scripts/tbwt_tiadeche_final.rs2"
TBWT_TINSAY_FINAL = CONTENT / "osrs243/areas/area_karamja/scripts/tbwt_tinsay_final.rs2"
TBWT_TAMAYU_SHOP = CONTENT / "osrs243/shop/tai_bwo_wannai/scripts/tamayus_spear_stall__1.rs2"
TBWT_TIADECHE_SHOP = CONTENT / "osrs243/shop/tai_bwo_wannai/scripts/tiadeches_karambwan_stall.rs2"
TBWT_TAMAYU_STOCK = CONTENT / "osrs243/shop/tai_bwo_wannai/configs/tamayus_spear_stall__1.inv"
TBWT_TIADECHE_STOCK = CONTENT / "osrs243/shop/tai_bwo_wannai/configs/tiadeches_karambwan_stall.inv"
TBWT_COMBAT_NPC = CONTENT / "osrs243/npc/configs/combat_stats.generated.npc"
TROLL_CORE = CONTENT / "osrs243/quests/quest_troll/scripts/quest_troll.rs2"
TROLL_DAD = CONTENT / "osrs243/quests/quest_troll/scripts/troll_champion.rs2"
TROLL_GUARDS = CONTENT / "osrs243/quests/quest_troll/scripts/troll_stronghold_camp_guard.rs2"
TROLL_NPC = CONTENT / "osrs243/quests/quest_troll/configs/quest_troll.npc"
TROLL_GENERAL_DROP = CONTENT / "osrs243/drop_tables/scripts/troll_commander.rs2"
TROLL_GUARD_DROP = CONTENT / "osrs243/drop_tables/scripts/mountain_troll.rs2"
TROLL_DENULTH = CONTENT / "osrs243/quests/quest_death/scripts/death_denulth.rs2"
TROLL_DUNSTAN = CONTENT / "osrs243/quests/quest_death/scripts/death_dunstan.rs2"
TROLL_DAD_SPAWN = CONTENT / "osrs243/areas/world/configs/m45_56.spawn"
TROLL_PRISON_SPAWN = CONTENT / "osrs243/areas/world/configs/m44_157.spawn"
MORTTON_CORE = CONTENT / "osrs243/quests/quest_mortton/scripts/quest_mortton.rs2"
MORTTON_RAZMIRE = CONTENT / "osrs243/quests/quest_mortton/scripts/razmire_keelgan.rs2"
MORTTON_ULSQUIRE = CONTENT / "osrs243/quests/quest_mortton/scripts/ulsquire_shauncy.rs2"
MORTTON_AFFLICTED = CONTENT / "osrs243/quests/quest_mortton/scripts/afflicted.rs2"
MORTTON_SHADES = CONTENT / "osrs243/minigames/game_mortton/scripts/mortton_shades.rs2"
MORTTON_TEMPLE = CONTENT / "osrs243/minigames/game_mortton/scripts/flamtaer_temple.rs2"
MORTTON_PYRE = CONTENT / "osrs243/minigames/game_mortton/scripts/mortton_pyre.rs2"
MORTTON_CATACOMBS = CONTENT / "osrs243/minigames/game_mortton/scripts/mortton_catacombs.rs2"
MORTTON_COFFIN = CONTENT / "osrs243/minigames/game_mortton/scripts/mortton_coffin.rs2"
MORTTON_PYRE_CONFIG = CONTENT / "osrs243/minigames/game_mortton/configs/flamtaer_pyre.struct"
MORTTON_SHADE_CONFIG = CONTENT / "osrs243/minigames/game_mortton/configs/mortton_shades.struct"
MORTTON_COFFIN_CONFIG = CONTENT / "osrs243/minigames/game_mortton/configs/mortton_coffin.inv"
VIKING_NPC = CONTENT / "osrs243/quests/quest_viking/configs/quest_viking.npc"
VIKING_CONSTANT = CONTENT / "osrs243/quests/quest_viking/configs/quest_viking.constant"
VIKING_VARP = CONTENT / "osrs243/quests/quest_viking/configs/quest_viking.varp"
VIKING_SIGLI = CONTENT / "osrs243/quests/quest_viking/scripts/viking_sigli.rs2"
VIKING_THORVALD = CONTENT / "osrs243/quests/quest_viking/scripts/viking_thorvald.rs2"
VIKING_PEER = CONTENT / "osrs243/quests/quest_viking/scripts/viking_peer.rs2"
VIKING_CITIZENS = CONTENT / "osrs243/quests/quest_viking/scripts/viking_citizen_drops.rs2"
VIKING_GENERATED_ANIMS = CONTENT / "osrs243/npc/configs/npc_anims.generated.npc"
HORROR_INTERACTIONS = CONTENT / "osrs243/quests/quest_horror/scripts/horror_interactions.rs2"
HORROR_ENCOUNTER = CONTENT / "osrs243/quests/quest_horror/scripts/horror_encounter.rs2"
HORROR_JOSSIK = CONTENT / "osrs243/quests/quest_horror/scripts/horror_jossik.rs2"
HORROR_NPC = CONTENT / "osrs243/quests/quest_horror/configs/quest_horror.npc"
HORROR_VARP = CONTENT / "osrs243/quests/quest_horror/configs/quest_horror.varp"
HORROR_CONSTANT = CONTENT / "osrs243/quests/quest_horror/configs/quest_horror.constant"
HORROR_GUNNJORN = CONTENT / "osrs243/areas/area_barbarian_outpost/scripts/gunnjorn.rs2"
HORROR_MAGIC = CONTENT / "osrs243/skill_combat/scripts/player/player_magic.rs2"
HORROR_GENERATED_ANIMS = CONTENT / "osrs243/npc/configs/npc_anims.generated.npc"
HORROR_HIT_FUNNEL = CONTENT / "osrs243/skill_combat/scripts/player/player_hit_npc_prepare.rs2"
MM1_DEMON = CONTENT / "osrs243/quests/quest_mm/scripts/mm_demon.rs2"
MM1_NPC = CONTENT / "osrs243/quests/quest_mm/configs/quest_mm.npc"
MM1_VARP = CONTENT / "osrs243/quests/quest_mm/configs/quest_mm.varp"
MM1_GARKOR = CONTENT / "osrs243/quests/quest_mm/scripts/mm_garkor.rs2"
MM1_ZOOKNOCK = CONTENT / "osrs243/quests/quest_mm/scripts/mm_zooknock.rs2"
MM1_NARNODE = CONTENT / "osrs243/quests/quest_mm/scripts/mm_narnode.rs2"
MM1_DAERO = CONTENT / "osrs243/quests/quest_mm/scripts/mm_daero.rs2"
MM1_GENERATED_ANIMS = CONTENT / "osrs243/npc/configs/npc_anims.generated.npc"
HMQ_DAYTH = CONTENT / "osrs243/quests/quest_hauntedmine/scripts/hauntedmine_dayth.rs2"
HMQ_DUNGEON = CONTENT / "osrs243/quests/quest_hauntedmine/scripts/hauntedmine_dungeon.rs2"
HMQ_ZEALOT = CONTENT / "osrs243/quests/quest_hauntedmine/scripts/hauntedmine_zealot.rs2"
HMQ_NPC = CONTENT / "osrs243/quests/quest_hauntedmine/configs/quest_hauntedmine.npc"
HMQ_VARP = CONTENT / "osrs243/quests/quest_hauntedmine/configs/quest_hauntedmine.varp"
HMQ_CONSTANT = CONTENT / "osrs243/quests/quest_hauntedmine/configs/quest_hauntedmine.constant"
HMQ_STRINGING = CONTENT / "osrs243/skill_crafting/scripts/jewellery/stringing.rs2"
HMQ_GENERATED_ANIMS = CONTENT / "osrs243/npc/configs/npc_anims.generated.npc"
TROLLLOVE_ARRG = CONTENT / "osrs243/quests/quest_troll_love/scripts/trollromance_arrg.rs2"
TROLLLOVE_ARRG_FIGHT = CONTENT / "osrs243/quests/quest_troll_love/scripts/trollromance_arrg_fight.rs2"
TROLLLOVE_BURTHORPE = CONTENT / "osrs243/quests/quest_troll_love/scripts/trollromance_burthorpe.rs2"
TROLLLOVE_SLED = CONTENT / "osrs243/quests/quest_troll_love/scripts/trollromance_sled.rs2"
TROLLLOVE_UG = CONTENT / "osrs243/quests/quest_troll_love/scripts/trollromance_ug.rs2"
TROLLLOVE_NPC = CONTENT / "osrs243/quests/quest_troll_love/configs/quest_troll_love.npc"
TROLLLOVE_VARP = CONTENT / "osrs243/quests/quest_troll_love/configs/quest_troll_love.varp"
TROLLLOVE_CONSTANT = CONTENT / "osrs243/quests/quest_troll_love/configs/quest_troll_love.constant"
TROLLLOVE_DUNSTAN = CONTENT / "osrs243/quests/quest_death/scripts/death_dunstan.rs2"
TROLLLOVE_GENERATED_ANIMS = CONTENT / "osrs243/npc/configs/npc_anims.generated.npc"
ROUTEQUEST_ROUTE = CONTENT / "osrs243/quests/quest_routequest/scripts/routequest_start_and_route.rs2"
ROUTEQUEST_HIDEOUT = CONTENT / "osrs243/quests/quest_routequest/scripts/routequest_hideout.rs2"
ROUTEQUEST_HOUND = CONTENT / "osrs243/quests/quest_routequest/scripts/routequest_hound.rs2"
MDQ_KENDAL = CONTENT / "osrs243/quests/quest_mountaindaughter/scripts/mountaindaughter_kendal.rs2"
ROUTEQUEST_NPC = CONTENT / "osrs243/quests/quest_routequest/configs/quest_routequest.npc"
ROUTEQUEST_VARP = CONTENT / "osrs243/quests/quest_routequest/configs/quest_routequest.varp"
ROUTEQUEST_CONSTANT = CONTENT / "osrs243/quests/quest_routequest/configs/quest_routequest.constant"
ROUTEQUEST_MYREQUE2 = CONTENT / "osrs243/quests/quest_inaidofthemyreque/scripts/myreque2_hideout.rs2"
FENK_CORE = CONTENT / "osrs243/quests/quest_fenkenstrain/scripts/fenkenstrain.rs2"
FENK_FINISH = CONTENT / "osrs243/quests/quest_fenkenstrain/scripts/fenkenstrain_finish.rs2"
FENK_PARTS = CONTENT / "osrs243/quests/quest_fenkenstrain/scripts/fenkenstrain_parts.rs2"
FENK_LIGHTNING = CONTENT / "osrs243/quests/quest_fenkenstrain/scripts/fenkenstrain_lightning.rs2"
FENK_CONSTANT = CONTENT / "osrs243/quests/quest_fenkenstrain/configs/fenkenstrain.constant"
FENK_EXPERIMENT_DROP = CONTENT / "osrs243/drop_tables/scripts/wiki_experiment.rs2"
FENK_SMELTING = CONTENT / "osrs243/skill_smithing/scripts/smelting/smelting.rs2"
FENK_GENERATED_COMBAT = CONTENT / "osrs243/npc/configs/combat_stats.generated.npc"
ROVING_CONSTANT = CONTENT / "osrs243/quests/quest_rovingelves/configs/quest_rovingelves.constant"
ROVING_MOSS = CONTENT / "osrs243/quests/quest_rovingelves/scripts/rovingelves_mossgiant.rs2"
ROVING_SEED = CONTENT / "osrs243/quests/quest_rovingelves/scripts/rovingelves_seed.rs2"
ROVING_ELUNED = CONTENT / "osrs243/quests/quest_rovingelves/scripts/rovingelves_eluned.rs2"
ROVING_ISLWYN = CONTENT / "osrs243/quests/quest_rovingelves/scripts/rovingelves_islwyn.rs2"
ROVING_WATERFALL_LOCS = CONTENT / "osrs243/quests/quest_waterfall/scripts/quest_waterfall_locs.rs2"
ROVING_LEVEL_REQUIRE = CONTENT / "osrs243/skill_combat/scripts/levelrequire.rs2"
ROVING_GENERATED_COMBAT = CONTENT / "osrs243/npc/configs/combat_stats.generated.npc"
AHOY_CONSTANT = CONTENT / "osrs243/quests/quest_ghostsahoy/configs/ghostsahoy.constant"
AHOY_VARP = CONTENT / "osrs243/quests/quest_ghostsahoy/configs/ghostsahoy.varp"
AHOY_NPC = CONTENT / "osrs243/quests/quest_ghostsahoy/configs/ghostsahoy.npc"
AHOY_BOOK = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_book.rs2"
AHOY_HUB = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_hub.rs2"
AHOY_MANUAL = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_manual.rs2"
AHOY_ROBES = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_robes.rs2"
AHOY_SHARED = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_shared.rs2"
AHOY_CRONE = CONTENT / "osrs243/quests/quest_ghostsahoy/scripts/ahoy_crone.rs2"
AHOY_COOKING = CONTENT / "osrs243/skill_cooking/scripts/cooking.rs2"
AHOY_DYES = CONTENT / "osrs243/skill_crafting/scripts/dye_cape.rs2"
COMBAT_STATS = CONTENT / "osrs243/skill_combat/combat_stats.rs2"
PLAYER_DEATH = CONTENT / "osrs243/player/death.rs2"
PLAYER_LOGOUT = CONTENT / "osrs243/player/logout.rs2"
PLAYER_LOGIN = CONTENT / "osrs243/player/login.rs2"
PLAYER_DROP = CONTENT / "osrs243/player/scripts/drop.rs2"
CRUMBLE_UNDEAD = CONTENT / "osrs243/skill_combat/scripts/player/spells/crumble_undead.rs2"
COMBAT_XP = CONTENT / "osrs243/skill_combat/combat.rs2"
SHOP_GENERATOR = ROOT / "tools/gen_shop_scripts.py"
QUEST_MANIFEST_GENERATOR = ROOT / "tools/generate_quest_combat_manifest.py"
PIP_MYREQUE_WELL = CONTENT / "osrs243/quests/quest_inaidofthemyreque/scripts/myreque2_rod.rs2"
PIP_WORLD_SPAWN = CONTENT / "osrs243/areas/world/configs/m53_154.spawn"
POWERED_STAFF = CONTENT / "osrs243/skill_combat/scripts/player/gear/powered_staff.rs2"
PLAYER_HIT_FUNNEL = CONTENT / "osrs243/skill_combat/scripts/player/player_hit_npc_prepare.rs2"
COMBAT_PARAM = CONTENT / "osrs243/skill_combat/configs/combat.param"
SPELL_CONSTANTS = CONTENT / "osrs243/skill_combat/configs/magic/spells.constant"
PLAYER_MAGIC = CONTENT / "osrs243/skill_combat/scripts/player/player_magic.rs2"
MOCK_HEADER = ROOT / "src/torirsserver/torirs_server.h"
MOCK_WORLD = ROOT / "src/torirsserver/torirs_server_world.c"
# The self-test was split out of the world; its assertions are still part of
# what this contract reads, so the two are read as one text.
MOCK_WORLD_SELFTEST = ROOT / "src/torirsserver/torirs_server_world_selftest.c"
MOCK_ENCODE = ROOT / "src/torirsserver/torirs_server_encode.c"
MOCK_SCRIPTS = ROOT / "src/torirsserver/torirs_server_scripts.c"
MOCK_NPC_OPS = ROOT / "src/torirsserver/torirs_server_ops_npc.c"
MOCK_CONTENT = ROOT / "src/torirsserver/torirs_server_content.c"
MOCK_CONTENT_HEADER = ROOT / "src/torirsserver/torirs_server_content.h"
CONTENT_REGISTER = ROOT / "src/content/content_register.c"
CONTENT_INI = ROOT / "OSRS-Content/osrs-content/content.ini"
CONTENT_TREE = ROOT / "OSRS-Content/osrs-content"
sys.path.insert(0, str(ROOT / "tools"))
import name_ids  # noqa: E402  (tools/name_ids.py)
CATEGORY_PACK = Path(name_ids.tree_pack(str(CONTENT_TREE))) / "category.pack"


def our_names(ns: str) -> set[str]:
    """Every name our tables list for `ns` (pack/<rev>/<ns>.names, the tree's and
    every lane's). A server-only name stores no id: the build numbers it."""
    return set(name_ids.id_map(str(CONTENT_TREE), ns))


def our_pinned(ns: str) -> dict[str, int]:
    """name -> id of the names the tree's pack/<rev>/<ns>.names pins (`id=name`):
    the records the client cache holds, at the ids that cache fixes."""
    pinned = name_ids.pinned(str(CONTENT_TREE), ns)
    return {n: i for n, i in name_ids.id_map(str(CONTENT_TREE), ns).items() if n in pinned}


def _load_var_names() -> dict[str, str]:
    """Base name -> spelled name. Var names carry their kind and id
    (`ca_tier_status_hard` is `varb<id>_ca_tier_status_hard`), so a needle
    built from a base name goes through this."""
    tree = ROOT / "OSRS-Content/osrs-content"
    names = {}
    spelled = []
    for path in (tree / "configs/osrs243/all.varbit.compack", tree / "configs/osrs243/all.varp.compack",
                 tree / "configs/osrs243/all.varc.compack"):
        spelled += re.findall(r"^\d+=(\S+)", path.read_text(errors="replace"), re.M)
    spelled += sorted(our_names("varp"))
    for name in spelled:
        m = re.match(r"^var[bpc]\d+_(.+)$", name)
        if m:
            names[m.group(1)] = name
    return names


# The generated layers are gone since `cachepack organize` (docs/ORGANIZE.md):
# their records are authored whole in their homes. A check that read the combat
# stats layer reads osrs243's npc records (the files its list names); the
# animation layer's checks asked that it duplicate no authored block, which no
# layer can any more (one home per record), so it reads as empty.
_GONE_LAYERS = {
    "combat_stats.generated.npc": "npc",
    "npc_anims.generated.npc": None,
    "server_fields.generated.npc": "npc",
}
_TREE = ROOT / "OSRS-Content/osrs-content"


def _config(path: Path, **_) -> str:
    """A config file's text as config_text.read_text gives it, `server_param=`
    read as `param=` (the record's param, docs/ORGANIZE.md part 4). The gone
    export `configs/osrs243/all.<type>` reads as osrs243's <type> records."""
    path = Path(path)
    if path.name in _GONE_LAYERS and not path.exists():
        kind = _GONE_LAYERS[path.name]
        return config_text.revision_text(_TREE, "osrs243", kind) if kind else ""
    gone_export = re.fullmatch(r"all\.([a-z]+)", path.name)
    if gone_export and path.parent.name == "osrs243" and not path.exists():
        return config_text.revision_text(_TREE, "osrs243", gone_export.group(1))
    return re.sub(r"^server_param=", "param=", config_text.read_text(path), flags=re.M)


def _blocks_stating(text: str, names: tuple[str, ...], line: str) -> int:
    """How many of the named blocks of a records file state `line`: a home file
    holds its area's other records too (docs/ORGANIZE.md), so a count over the
    whole file counts theirs."""
    count = 0
    for block in re.split(r"^(?=\[)", text, flags=re.M):
        head = block.split("\n", 1)[0].strip()
        if head[1:-1] in names and head.endswith("]") and \
                any(l.strip().split(" //")[0].strip() == line for l in block.splitlines()):
            count += 1
    return count


VAR_NAMES = _load_var_names()


def require(condition: bool, message: str) -> None:
    if not condition:
        raise ValueError(message)


def require_text(text: str, needles: tuple[str, ...], scope: str) -> None:
    for needle in needles:
        require(needle in text, f"{scope}: missing {needle!r}")


def check_manifest() -> None:
    data = json.loads(MANIFEST.read_text())
    rows = data["encounters"]
    require(len(rows) == 145, "manifest: expected 145 quest/miniquest units")
    matches = [row for row in rows if row["id"] == "quest-demon-slayer"]
    require(len(matches) == 1, "manifest: expected exactly one Demon Slayer row")
    row = matches[0]
    require(row["implementation_status"] == "implementation-in-progress", "Demon Slayer: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(row[key]), f"Demon Slayer: empty evidence field {key}")
    witch = [row for row in rows if row["id"] == "quest-witch-s-house"]
    require(len(witch) == 1, "manifest: expected exactly one Witch's House row")
    require(witch[0]["implementation_status"] == "implementation-in-progress",
            "Witch's House: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(witch[0][key]), f"Witch's House: empty evidence field {key}")
    arena = [row for row in rows if row["id"] == "quest-fight-arena"]
    require(len(arena) == 1, "manifest: expected exactly one Fight Arena row")
    require(arena[0]["implementation_status"] == "implementation-in-progress",
            "Fight Arena: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(arena[0][key]), f"Fight Arena: empty evidence field {key}")
    hazeel = [row for row in rows if row["id"] == "quest-hazeel-cult"]
    require(len(hazeel) == 1, "manifest: expected exactly one Hazeel Cult row")
    require(hazeel[0]["implementation_status"] == "implementation-in-progress",
            "Hazeel Cult: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(hazeel[0][key]), f"Hazeel Cult: empty evidence field {key}")
    grand = [row for row in rows if row["id"] == "quest-the-grand-tree"]
    require(len(grand) == 1, "manifest: expected exactly one The Grand Tree row")
    require(grand[0]["implementation_status"] == "implementation-in-progress",
            "The Grand Tree: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(grand[0][key]), f"The Grand Tree: empty evidence field {key}")
    upass = [row for row in rows if row["id"] == "quest-underground-pass"]
    require(len(upass) == 1, "manifest: expected exactly one Underground Pass row")
    require(upass[0]["implementation_status"] == "implementation-in-progress",
            "Underground Pass: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(upass[0][key]), f"Underground Pass: empty evidence field {key}")
    observatory = [row for row in rows if row["id"] == "quest-observatory-quest"]
    require(len(observatory) == 1,
            "manifest: expected exactly one Observatory Quest row")
    require(observatory[0]["implementation_status"] == "implementation-in-progress",
            "Observatory Quest: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(observatory[0][key]),
                f"Observatory Quest: empty evidence field {key}")
    tourist = [row for row in rows if row["id"] == "quest-the-tourist-trap"]
    require(len(tourist) == 1,
            "manifest: expected exactly one The Tourist Trap row")
    require(tourist[0]["implementation_status"] == "implementation-in-progress",
            "The Tourist Trap: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(tourist[0][key]),
                f"The Tourist Trap: empty evidence field {key}")
    watchtower = [row for row in rows if row["id"] == "quest-watchtower"]
    require(len(watchtower) == 1,
            "manifest: expected exactly one Watchtower row")
    require(watchtower[0]["implementation_status"] == "implementation-in-progress",
            "Watchtower: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(watchtower[0][key]),
                f"Watchtower: empty evidence field {key}")
    legends = [row for row in rows if row["id"] == "quest-legends-quest"]
    require(len(legends) == 1,
            "manifest: expected exactly one Legends' Quest row")
    require(legends[0]["implementation_status"] == "implementation-in-progress",
            "Legends' Quest: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(legends[0][key]),
                f"Legends' Quest: empty evidence field {key}")
    chompy = [row for row in rows if row["id"] == "quest-big-chompy-bird-hunting"]
    require(len(chompy) == 1,
            "manifest: expected exactly one Big Chompy Bird Hunting row")
    require(chompy[0]["implementation_status"] == "implementation-in-progress",
            "Big Chompy Bird Hunting: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(chompy[0][key]),
                f"Big Chompy Bird Hunting: empty evidence field {key}")
    for quest_id, name in (
        ("quest-elemental-workshop-i", "Elemental Workshop I"),
        ("quest-elemental-workshop-ii", "Elemental Workshop II"),
    ):
        elemental = [row for row in rows if row["id"] == quest_id]
        require(len(elemental) == 1, f"manifest: expected exactly one {name} row")
        require(elemental[0]["implementation_status"] == "implementation-in-progress",
                f"{name}: status drift")
        for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
            require(bool(elemental[0][key]), f"{name}: empty evidence field {key}")
    nature = [row for row in rows if row["id"] == "quest-nature-spirit"]
    require(len(nature) == 1, "manifest: expected exactly one Nature Spirit row")
    require(nature[0]["implementation_status"] == "implementation-in-progress",
            "Nature Spirit: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(nature[0][key]), f"Nature Spirit: empty evidence field {key}")
    priest = [row for row in rows if row["id"] == "quest-priest-in-peril"]
    require(len(priest) == 1, "manifest: expected exactly one Priest in Peril row")
    require(priest[0]["implementation_status"] == "implementation-in-progress",
            "Priest in Peril: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(priest[0][key]), f"Priest in Peril: empty evidence field {key}")
    regicide = [row for row in rows if row["id"] == "quest-regicide"]
    require(len(regicide) == 1, "manifest: expected exactly one Regicide row")
    require(regicide[0]["implementation_status"] == "implementation-in-progress",
            "Regicide: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(regicide[0][key]), f"Regicide: empty evidence field {key}")
    tbwt = [row for row in rows if row["id"] == "quest-tai-bwo-wannai-trio"]
    require(len(tbwt) == 1, "manifest: expected exactly one Tai Bwo Wannai Trio row")
    require(tbwt[0]["implementation_status"] == "implementation-in-progress",
            "Tai Bwo Wannai Trio: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals", "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(tbwt[0][key]), f"Tai Bwo Wannai Trio: empty evidence field {key}")
    revisions = {audit["revision"] for audit in tbwt[0]["source_audits"]}
    require({15265886, 15267185, 15302415, 15217840, 15196252,
             14918139, 15070106, 15196408, 15206313} <= revisions,
            "Tai Bwo Wannai Trio: pinned Wiki audit set drifted")
    troll = [row for row in rows if row["id"] == "quest-troll-stronghold"]
    require(len(troll) == 1, "manifest: expected exactly one Troll Stronghold row")
    require(troll[0]["implementation_status"] == "implementation-in-progress",
            "Troll Stronghold: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(troll[0][key]), f"Troll Stronghold: empty evidence field {key}")
    revisions = {audit["revision"] for audit in troll[0]["source_audits"]}
    require({15231622, 14728817, 15263286, 15199512, 15267877,
             15199781, 15199816, 15267891, 15185591, 15185592,
             15031769, 15003284, 15289542, 15284766} <= revisions,
            "Troll Stronghold: pinned Wiki audit set drifted")
    mortton = [row for row in rows if row["id"] == "quest-shades-of-mort-ton"]
    require(len(mortton) == 1, "manifest: expected exactly one Shades of Mort'ton row")
    require(mortton[0]["implementation_status"] == "implementation-in-progress",
            "Shades of Mort'ton: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(mortton[0][key]), f"Shades of Mort'ton: empty evidence field {key}")
    revisions = {audit["revision"] for audit in mortton[0]["source_audits"]}
    require({15292280, 14988872, 15263293, 15199268, 15299270,
             15214951, 15185388, 15183419, 15214952, 15115043,
             14879578, 15285193, 15233566, 15200239} <= revisions,
            "Shades of Mort'ton: pinned Wiki audit set drifted")
    fremennik = [row for row in rows if row["id"] == "quest-the-fremennik-trials"]
    require(len(fremennik) == 1,
            "manifest: expected exactly one The Fremennik Trials row")
    require(fremennik[0]["implementation_status"] == "implementation-in-progress",
            "The Fremennik Trials: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(fremennik[0][key]),
                f"The Fremennik Trials: empty evidence field {key}")
    revisions = {audit["revision"] for audit in fremennik[0]["source_audits"]}
    require({15292303, 15290109, 15263294, 15293789, 15215949,
             15184168, 15183020, 15239757, 15136941, 15199225,
             15199667, 15199668, 15199666, 15183561} <= revisions,
            "The Fremennik Trials: pinned Wiki audit set drifted")
    horror = [row for row in rows if row["id"] == "quest-horror-from-the-deep"]
    require(len(horror) == 1,
            "manifest: expected exactly one Horror from the Deep row")
    require(horror[0]["implementation_status"] == "implementation-in-progress",
            "Horror from the Deep: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(horror[0][key]),
                f"Horror from the Deep: empty evidence field {key}")
    revisions = {audit["revision"] for audit in horror[0]["source_audits"]}
    require({15294310, 15080801, 15263295, 15274475, 15199457,
             15254124, 15174921, 15196239, 15183873, 15300898,
             15300896, 15294284} <= revisions,
            "Horror from the Deep: pinned Wiki audit set drifted")
    mm1 = [row for row in rows if row["id"] == "quest-monkey-madness-i"]
    require(len(mm1) == 1,
            "manifest: expected exactly one Monkey Madness I row")
    require(mm1[0]["implementation_status"] == "implementation-in-progress",
            "Monkey Madness I: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(mm1[0][key]), f"Monkey Madness I: empty evidence field {key}")
    revisions = {audit["revision"] for audit in mm1[0]["source_audits"]}
    require({15302455, 15257376, 15263300, 15199289, 15182884,
             15238361, 15238401, 15286805} <= revisions,
            "Monkey Madness I: pinned Wiki audit set drifted")
    haunted = [row for row in rows if row["id"] == "quest-haunted-mine"]
    require(len(haunted) == 1,
            "manifest: expected exactly one Haunted Mine row")
    require(haunted[0]["implementation_status"] == "implementation-in-progress",
            "Haunted Mine: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(haunted[0][key]), f"Haunted Mine: empty evidence field {key}")
    revisions = {audit["revision"] for audit in haunted[0]["source_audits"]}
    require({15292305, 14834641, 15263301, 15234627, 15183506,
             15183507, 15183505, 15183508, 15241628} <= revisions,
            "Haunted Mine: pinned Wiki audit set drifted")
    troll_love = [row for row in rows if row["id"] == "quest-troll-romance"]
    require(len(troll_love) == 1,
            "manifest: expected exactly one Troll Romance row")
    require(troll_love[0]["implementation_status"] == "implementation-in-progress",
            "Troll Romance: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(troll_love[0][key]), f"Troll Romance: empty evidence field {key}")
    revisions = {audit["revision"] for audit in troll_love[0]["source_audits"]}
    require({15292383, 14845426, 15263302, 15215810, 15239793,
             15185234, 15184737, 15095285, 15109118} <= revisions,
            "Troll Romance: pinned Wiki audit set drifted")
    myreque = [row for row in rows if row["id"] == "quest-in-search-of-the-myreque"]
    require(len(myreque) == 1,
            "manifest: expected exactly one In Search of the Myreque row")
    require(myreque[0]["implementation_status"] == "implementation-in-progress",
            "In Search of the Myreque: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(myreque[0][key]),
                f"In Search of the Myreque: empty evidence field {key}")
    revisions = {audit["revision"] for audit in myreque[0]["source_audits"]}
    require({15292283, 14479041, 15286926, 15199509, 15013176, 15263062} <= revisions,
            "In Search of the Myreque: pinned Wiki audit set drifted")
    fenk = [row for row in rows if row["id"] == "quest-creature-of-fenkenstrain"]
    require(len(fenk) == 1,
            "manifest: expected exactly one Creature of Fenkenstrain row")
    require(fenk[0]["implementation_status"] == "implementation-in-progress",
            "Creature of Fenkenstrain: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(fenk[0][key]),
                f"Creature of Fenkenstrain: empty evidence field {key}")
    revisions = {audit["revision"] for audit in fenk[0]["source_audits"]}
    require({15292324, 15087904, 15263305, 15199186, 15184609,
             15201910, 14684724} <= revisions,
            "Creature of Fenkenstrain: pinned Wiki audit set drifted")
    roving = [row for row in rows if row["id"] == "quest-roving-elves"]
    require(len(roving) == 1,
            "manifest: expected exactly one Roving Elves row")
    require(roving[0]["implementation_status"] == "implementation-in-progress",
            "Roving Elves: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(roving[0][key]), f"Roving Elves: empty evidence field {key}")
    revisions = {audit["revision"] for audit in roving[0]["source_audits"]}
    require({15292285, 14458305, 15272093, 15199663, 15267068,
             15184516, 15201942, 15292719, 15291690} <= revisions,
            "Roving Elves: pinned Wiki audit set drifted")
    ahoy = [row for row in rows if row["id"] == "quest-ghosts-ahoy"]
    require(len(ahoy) == 1,
            "manifest: expected exactly one Ghosts Ahoy row")
    require(ahoy[0]["implementation_status"] == "implementation-in-progress",
            "Ghosts Ahoy: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(ahoy[0][key]), f"Ghosts Ahoy: empty evidence field {key}")
    revisions = {audit["revision"] for audit in ahoy[0]["source_audits"]}
    require({15297463, 15297469, 15297814, 15272821, 15185508,
             14888479, 15297464, 15293864, 14768954} <= revisions,
            "Ghosts Ahoy: pinned Wiki audit set drifted")
    osf = [row for row in rows if row["id"] == "quest-one-small-favour"]
    require(len(osf) == 1,
            "manifest: expected exactly one One Small Favour row")
    require(osf[0]["implementation_status"] == "implementation-in-progress",
            "One Small Favour: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(osf[0][key]),
                f"One Small Favour: empty evidence field {key}")
    urls = {audit["url"] for audit in osf[0]["source_audits"]}
    require({
        "https://oldschool.runescape.wiki/w/One_Small_Favour",
        "https://oldschool.runescape.wiki/w/One_Small_Favour/Quick_guide",
        "https://oldschool.runescape.wiki/w/Slagilith",
        "https://oldschool.runescape.wiki/w/Dwarf_gang_member",
        "https://oldschool.runescape.wiki/w/Animate_rock_scroll",
    } <= urls, "One Small Favour: live Wiki audit set drifted")
    contact = [row for row in rows if row["id"] == "quest-contact"]
    require(len(contact) == 1, "manifest: expected exactly one Contact! row")
    require(contact[0]["implementation_status"] == "implementation-in-progress",
            "Contact!: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(contact[0][key]), f"Contact!: empty evidence field {key}")
    revisions = {audit["revision"] for audit in contact[0]["source_audits"]}
    require({15328051, 15327950, 15233716, 15281959, 15281960, 15200671} <= revisions,
            "Contact!: pinned Wiki audit set drifted")
    swan = [row for row in rows if row["id"] == "quest-swan-song"]
    require(len(swan) == 1, "manifest: expected exactly one Swan Song row")
    require(swan[0]["implementation_status"] == "implementation-in-progress",
            "Swan Song: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(swan[0][key]), f"Swan Song: empty evidence field {key}")
    revisions = {audit["revision"] for audit in swan[0]["source_audits"]}
    require({15215925, 15329222, 15359363} <= revisions,
            "Swan Song: pinned Wiki audit set drifted")


def check_delrith() -> None:
    # Rebuilt from RSProx index 4375 (docs/rsprox-analysis/quests/demon_slayer.md):
    # the circle watcher, a copy per summoning and per fight, zero hitpoints as
    # the weakening (death_script), the incantation as five "Select a word" menus.
    script = DELRITH.read_text()
    require_text(
        script,
        (
            "[mapzone,0_50_52]",
            "[timer,demon_circle]",
            "[proc,demon_fight_enter]",
            "[proc,demon_circle_leave]",
            "[proc,demon_slayer_init_incantation]",
            "[proc,demon_slayer_incantation_word](int $word)(string)",
            "[proc,demon_slayer_incantation_text]()(string)",
            "[proc,demon_slayer_say_word](int $last)(int)",
            "[proc,demon_slayer_incantation_ready]()(boolean)",
            "%varbit_delrith_incantation_1 = random(5);",
            "def_int $word_5 = ~demon_slayer_say_word(1);",
            "calc($word_5 - 1) = %varbit_delrith_incantation_5",
            "[opnpc2,delrith]",
            "@player_combat_start;",
            "[apnpc2,delrith]",
            "@player_combat_start_ap;",
            "[ai_queue3,delrith]",
            "npc_changetype(delrith_weakened, ^demon_actor_ticks);",
            "[opnpc1,delrith_weakened]",
            "queue(demon_slayer_incantation, 0, npc_uid);",
            "[queue,demon_slayer_incantation](npc_uid $delrith)",
            "npc_finduid($delrith)",
            "npc_statheal(hitpoints, 0, 100);",
            "npc_del;",
            "queue(demon_slayer_complete, 0, 0);",
        ),
        "Delrith",
    )
    require("npc_find(coord, delrith_weakened" not in script, "Delrith: ambiguous radius lookup restored")
    require("~p_choice4(" not in script, "Delrith: fixed whole-chant menu restored")
    require("Zaree" not in script, "Delrith: non-incantation word restored")

    npc = _config(DELRITH_NPC)
    require_text(
        npc,
        ("[delrith]", "hitpoints=7", "param=attackrate,6", "param=damagetype,2", "[delrith_weakened]"),
        "Delrith NPC config",
    )
    require(_blocks_stating(npc, ("delrith", "delrith_weakened"), "param=death_drop,null") == 2, "Delrith NPC config: both forms must have null drops")

    varp = _config(DELRITH_VARP)
    require_text(
        varp,
        (
            "[varp_torirs_demon_delrith_engaged]",
            "scope=temp",
            "[varp_torirs_demon_incantation_1]",
            "[varp_torirs_demon_incantation_2]",
            "[varp_torirs_demon_incantation_3]",
            "[varp_torirs_demon_incantation_4]",
            "[varp_torirs_demon_incantation_5]",
        ),
        "Delrith engagement/incantation state",
    )

    aris = ARIS.read_text()
    require_text(
        aris,
        (
            "[label,demon_aris_start]",
            "~demon_wally_scene;",
            "[proc,demon_aris_incantation]",
            "~demon_slayer_incantation_text",
            "Have you got that?",
        ),
        "Aris incantation reminder",
    )
    require(
        "Carlem... Aber... Camerinthum... Purchai... Gabindo" not in aris,
        "Aris: fixed incantation reminder restored",
    )


def check_owned_npc_runtime() -> None:
    header = MOCK_HEADER.read_text()
    world = MOCK_WORLD.read_text() + MOCK_WORLD_SELFTEST.read_text()
    encode = MOCK_ENCODE.read_text()
    scripts = MOCK_SCRIPTS.read_text()
    npc_ops = MOCK_NPC_OPS.read_text()
    require_text(
        header,
        ("ToriRSServer_WorldNpcVisibleTo", "owned npcs are private to the exact login"),
        "owned NPC API",
    )
    require_text(
        world,
        (
            "ToriRSServer_WorldNpcVisibleTo(",
            "ToriRSServer_WorldNpcOwner(srv, npc) == player",
            "an owned npc is hidden from another player",
            "abandoned private encounter actor",
        ),
        "owned NPC lifecycle",
    )
    require(encode.count("ToriRSServer_WorldNpcVisibleTo(srv, npc, player)") >= 4,
            "owned NPC encoding: both wire paths must filter tracked and added NPCs")
    require(scripts.count("ToriRSServer_WorldNpcVisibleTo") >= 4,
            "owned NPC script lookup: find-all/find/finduid visibility gates missing")
    require(npc_ops.count("ToriRSServer_WorldNpcVisibleTo") >= 2,
            "owned NPC iterator lookup: zone/hunt visibility gates missing")

    require_text(
        CONTENT_REGISTER.read_text(),
        ('{ "varn",', "CONTENT_NAMES_AUTHORED", '{ "vars",'),
        "NPC/world variable namespace registry",
    )
    require_text(
        CONTENT_INI.read_text(),
        ("[namespace:varn]", "[namespace:vars]", "names     = authored"),
        "NPC/world variable namespace declarations",
    )
    require_text(
        MOCK_CONTENT_HEADER.read_text(),
        ("TORIRSSERVER_PACK_VARN", "TORIRSSERVER_PACK_VARS"),
        "NPC/world variable pack kinds",
    )
    require_text(
        MOCK_CONTENT.read_text(),
        (
            '[TORIRSSERVER_PACK_VARN] = "varn"',
            '[TORIRSSERVER_PACK_VARS] = "vars"',
            "highest >= TORIRSSERVER_NPC_VAR_MAX",
            "highest >= TORIRSSERVER_VARS_COUNT",
        ),
        "NPC/world variable allocation bounds",
    )
    require_text(
        scripts,
        (
            "case SS_OP_PUSH_VARN:", "npc->script_vars[varn]",
            "case SS_OP_POP_VARN:", "push_varn with no active npc",
            "pop_varn with no active npc",
        ),
        "NPC-local variable VM",
    )
    require({"chompy_baiter", "chompy_target_toad"} <= our_names("varn"),
            "NPC-local variable names (pack/<rev>/varn.names)")


def check_witches_experiment() -> None:
    script = WITCH_SCRIPT.read_text()
    require_text(
        script,
        (
            "[proc,ball_experiment_spawn]",
            "npc_setowner;",
            "[proc,ball_experiment_reset]",
            "[ai_queue3,shapeshifterglob]",
            "npc_changetype(shapeshifterspider, 500);",
            "[ai_queue3,shapeshifterspider]",
            "npc_changetype(shapeshifterbear, 500);",
            "[ai_queue3,shapeshifterbear]",
            "npc_changetype(shapeshifterwolf, 500);",
            "[ai_queue3,shapeshifterwolf]",
            "@defeat_witches_experiment;",
            "%varp_ballquest = ^ball_defeated_experiment;",
            "%varp_torirs_ball_shed_unlocked = 1;",
        ),
        "Witch's experiment",
    )
    require(script.count("npc_statheal(hitpoints, 0, 100);") == 6,
            "Witch's experiment: each intermediate/no-hero path must refill HP")
    require("npc_add(^ball_experiment_spawn_coord, shapeshifterspider" not in script,
            "Witch's experiment: spider must transform, not respawn")
    require("npc_add(^ball_experiment_spawn_coord, shapeshifterbear" not in script,
            "Witch's experiment: bear must transform, not respawn")
    require("npc_add(^ball_experiment_spawn_coord, shapeshifterwolf" not in script,
            "Witch's experiment: wolf must transform, not respawn")

    npc = _config(WITCH_NPC)
    for form, hp, attack, defence, strength, damage_type in (
        ("shapeshifterglob", 21, 18, 19, 10, 2),
        ("shapeshifterspider", 31, 28, 29, 20, 2),
        ("shapeshifterbear", 41, 38, 39, 30, 1),
        ("shapeshifterwolf", 51, 48, 49, 40, 0),
    ):
        require_text(
            npc,
            (
                f"[{form}]",
                f"hitpoints={hp}",
                f"attack={attack}",
                f"defence={defence}",
                f"strength={strength}",
                "param=attackrate,4",
                f"param=damagetype,{damage_type}",
            ),
            f"Witch's experiment NPC {form}",
        )
    require(_blocks_stating(npc, ("shapeshifterglob", "shapeshifterspider", "shapeshifterbear", "shapeshifterwolf"), "param=death_drop,null") == 4,
            "Witch's experiment: all four forms must suppress ordinary drops")
    require_text(_config(WITCH_VARP), ("[varp_torirs_ball_shed_unlocked]", "scope=temp"),
                 "Witch's House shed lock state")


def check_fight_arena() -> None:
    # Rev 241 (RSProx index 4395/4396): every round is fought in a private copy
    # of the arena's square (arena_cutscenes.rs2), so a fighter is private by
    # being in the player's own copy, not by npc_setowner.
    encounter = ARENA.read_text()
    require_text(
        encounter,
        (
            "[proc,arena_copy_enter]",
            "~map_instance_from_square(^arena_square);",
            "[proc,arena_round_enter]",
            "[proc,arena_round_fighter]",
            "~arena_fighter(~arena_copy_at(42, 29), arena_ogre, ~arena_copy_at(32, 27))",
            "~arena_fighter(~arena_copy_at(41, 23), arena_scorpion, ~arena_copy_at(31, 21))",
            "~arena_fighter(~arena_copy_at(43, 26), arena_bouncer, ~arena_copy_at(33, 24))",
            "~arena_fighter(~arena_copy_at(40, 17), general_khazard, ~arena_copy_at(40, 37))",
            "[label,arena_release_sammy]",
            "%varp_arenaquest = ^arena_entered_ogre_fight;",
            "[label,arena_general_scene]",
            "%varp_arenaquest = ^arena_sent_jail;",
            "[label,arena_bouncer_scene]",
            "[label,arena_freed_scene]",
            "%varp_arenaquest = ^arena_freed_servils;",
            "[label,arena_return_scene]",
            "%varp_arenaquest = ^arena_defeated_genkhazard;",
            "[ai_queue3,arena_ogre]",
            "[ai_queue3,arena_scorpion]",
            "[ai_queue3,arena_bouncer]",
            "[ai_queue3,general_khazard]",
            "[proc,arena_on_logout]",
            "obj_add(npc_coord, dorgesh_construction_bone, 1, ^lootdrop_duration);",
            "obj_add(npc_coord, dorgesh_construction_bone_curved, 1, ^lootdrop_duration);",
        ),
        "Fight Arena encounter",
    )
    require("random(400) = 0" in encounter and "random(5013) = 0" in encounter,
            "Fight Arena: Ogre tertiary drop rates drifted")
    # Bouncer drops nothing: the one recorded kill (RSProx 4396 [171..177]) sends no
    # obj_add, though the wiki lists vile ashes as always.
    require("vile_ashes" not in encounter, "Fight Arena: Bouncer's drop restored (none recorded)")
    require("npc_setowner" not in encounter,
            "Fight Arena: the rounds are private by their copy; an owner-private actor is the old port's")

    locs = ARENA_LOCS.read_text()
    require_text(
        locs,
        (
            "[oploc1,arena_guard_chest_shut]",
            "[oplocu,arena_jeremydoor]",
            "@arena_release_sammy;",
            "[oploc1,fightarena_door1]",
            "[oploc1,fightarena_door2]",
            '"Return to the arena?"',
        ),
        "Fight Arena route",
    )
    require_text(encounter, ("[oploc1,fightarena_door2_escape]", "[oploc2,fightarena_door2_escape]"),
                 "Fight Arena escape door")

    npc = _config(ARENA_NPC)
    for name, hp, attack, strength, defence, rate, style in (
        ("arena_ogre", 60, 54, 53, 53, 6, 2),
        ("arena_scorpion", 40, 40, 39, 34, 4, 0),
        ("arena_bouncer", 116, 120, 120, 120, 4, 0),
        ("general_khazard", 170, 75, 78, 80, 4, 1),
    ):
        require_text(
            npc,
            (
                f"[{name}]",
                f"hitpoints={hp}",
                f"attack={attack}",
                f"strength={strength}",
                f"defence={defence}",
                f"param=attackrate,{rate}",
                f"param=damagetype,{style}",
                "param=death_drop,null",
            ),
            f"Fight Arena NPC {name}",
        )

    # The spawn rows are read as ROWS (first word of every non-comment line after
    # "==== NPC ===="): a substring test passed on a comment that merely named one.
    curated_rows = set()
    in_npc = False
    for line in ARENA_SPAWN.read_text().splitlines():
        stripped = line.strip()
        if stripped.startswith("===="):
            in_npc = stripped.strip("= ").upper() == "NPC"
            continue
        if not in_npc or not stripped or stripped.startswith("//"):
            continue
        curated_rows.add(stripped.split()[0])
    for actor in ("lady_servil", "arena_guard2", "arena_guard3", "sammy_servil", "justin_servil",
                  "hengrad", "arena_guard_door_1", "arena_guard_door_2", "general_khazard_arena"):
        require(actor in curated_rows, f"Fight Arena spawn: missing {actor} spawn row")
    world_spawn = ARENA_WORLD_SPAWN.read_text()
    for actor in ("arena_ogre", "arena_scorpion", "arena_bouncer", "general_khazard ", "arena_guard"):
        require(actor not in curated_rows and actor not in world_spawn.split("==== NPC ====")[-1],
                f"Fight Arena: public spawn restored for {actor.strip()}")
    # (tools/gen_spawns.py, which kept these out of a regenerated world roster,
    # is retired: the roster is authored, and the spawn files are checked above.)

    lady = ARENA_LADY.read_text()
    require_text(
        lady,
        (
            "%varp_arenaquest = ^arena_complete;",
            "%varp_arenaquest = ^arena_complete_defeated_genkhazard;",
            "inv_add(inv, coins, 1000);",
            "stat_advance(attack, 121750);",
            "stat_advance(thieving, 21750);",
            "~quest_complete_rewards(quest_fightarena",
            "He tried, but I escaped.",
            "He tried, but I was able to defeat him.",
        ),
        "Fight Arena rewards and endings",
    )


def check_hazeel_cult() -> None:
    alomone = HAZEEL_ALOMONE.read_text()
    require_text(
        alomone,
        (
            "[zone,0_40_151_48_0]",
            "[zone,0_40_151_48_8]",
            "[proc,hazeelcult_spawn_alomone]",
            "npc_add(^hazeelcult_alomone_coord, alomone_hazeel_cultist_2op, 32000);",
            "npc_add(^hazeelcult_alomone_coord, alomone_hazeel_cultist_1op, 32000);",
            "[proc,hazeelcult_alomone_talk]",
            "[ai_queue3,alomone_hazeel_cultist_2op]",
            "obj_add(npc_coord, bones, 1, ^lootdrop_duration);",
            "%varp_hazeelcultquest = ^hazeelcult_finished_side_task;",
            "npc_add(0_40_151_47_5, hazeel, 100);",
        ),
        "Hazeel Cult Alomone",
    )
    require(alomone.count("npc_setowner;") == 3,
            "Hazeel Cult: both Alomone route variants and ritual Hazeel must be owner-private")
    require("obj_add(npc_coord, carnillean_armour" not in alomone,
            "Hazeel Cult: pre-2023 Alomone armour drop restored")

    npc = _config(HAZEEL_NPC)
    require_text(
        npc,
        (
            "[alomone_hazeel_cultist_2op]",
            "hitpoints=25",
            "attack=10",
            "strength=10",
            "defence=4",
            "param=attackrate,4",
            "param=damagetype,2",
            "param=death_drop,null",
        ),
        "Hazeel Cult Alomone NPC",
    )

    locs = HAZEEL_LOCS.read_text()
    require_text(
        locs,
        (
            "[oploc1,hazeelsewerraft]",
            "~hazeelcult_spawn_alomone;",
            "[oploc1,hazeel_chest_closed]",
            "Get away from that chest!",
            "~obj_gettotal(carnillean_armour) > 0",
            "inv_freespace(inv) < 1",
            "~hazeelcult_try_give(carnillean_armour, 1)",
            "[oploc1,carnilleanopenchest]",
            "~hazeelcult_try_give(hazeel_scroll, 1)",
        ),
        "Hazeel Cult route locs",
    )
    require_text(
        HAZEEL_CLAUS.read_text(),
        ("[oplocu,carnilleanrange]", "inv_del(inv, poison, 1);"),
        "Hazeel Cult poison range",
    )

    clivet = HAZEEL_CLIVET.read_text()
    require_text(
        clivet,
        (
            "[zone,0_40_151_0_16]",
            "[proc,hazeelcult_spawn_clivet]",
            "npc_add(^hazeelcult_clivet_coord, clivet_hazeel_cultist, 32000);",
            "npc_find(^hazeelcult_clivet_coord, clivet_hazeel_cultist_vis, 12, 0)",
            "npc_setowner;",
            "[proc,hazeelcult_clivet_talk]",
        ),
        "Hazeel Cult Clivet lifecycle",
    )
    require_text(
        HAZEEL_CERIL.read_text(),
        (
            "[proc,hazeelcult_spawn_mansion_actors]",
            "npc_add(^hazeelcult_ceril_coord, sir_ceril_carnillean, 32000);",
            "npc_add(^hazeelcult_guard_coord, guard_carnillean, 32000);",
            "npc_add(^hazeelcult_jones_coord, butler_jones_hazeel_cultist, 32000);",
        ),
        "Hazeel Cult mansion actor lifecycle",
    )
    require_text(
        SOTN.read_text(),
        ("~hazeelcult_alomone_talk;", "~hazeelcult_clivet_talk;"),
        "Hazeel Cult / Secrets of the North variant delegation",
    )


def check_grand_tree() -> None:
    glough = GRAND_GLOUGH.read_text()
    require_text(
        glough,
        (
            "[label,grandtree_glough_cutscene]",
            "[label,grandtree_glough_fight]",
            "npc_add(^grandtree_glough_watch, grandtree_glough_battle, 1000);",
            "npc_setowner;",
            "npc_add(^grandtree_demon_spawn, grandtree_blackdemon, 1000);",
            "if (npc_find(^grandtree_demon_spawn, grandtree_blackdemon, 20, 0) = false)",
        ),
        "The Grand Tree Glough/demon spawn",
    )
    require(glough.count("npc_setowner;") >= 2,
            "The Grand Tree: Glough and Black demon must both be owner-private")

    demon = GRAND_DEMON.read_text()
    require_text(
        demon,
        (
            "[ai_queue3,grandtree_blackdemon]",
            "$hero = p_finduid(uid);",
            "[label,grandtree_defeat_black_demon]",
            "%varp_grandtree = ^grandtree_defeated_black_demon;",
        ),
        "The Grand Tree Black demon death",
    )
    require("[ai_timer,grandtree_blackdemon]" not in demon,
            "The Grand Tree: distance/hero timer may not shorten the exact 1,000-tick lifetime")
    require("@black_demon_drop_table" not in demon,
            "The Grand Tree: generic Black demon loot restored")

    npc = _config(GRAND_NPC)
    require_text(
        npc,
        (
            "[grandtree_blackdemon]",
            "hitpoints=157",
            "attack=145",
            "strength=148",
            "defence=152",
            "param=attackrate,4",
            "param=damagetype,1",
            "param=elemental_weakness,^element_water",
            "param=elemental_weakness_percent,40",
            "[grandtree_foreman]",
            "hitpoints=20",
            "attack=20",
            "strength=20",
            "defence=20",
            "respawnrate=5",
        ),
        "The Grand Tree NPC overlays",
    )
    require(_blocks_stating(npc, ("grandtree_blackdemon", "grandtree_foreman"), "param=death_drop,null") == 2,
            "The Grand Tree: both custom death handlers must suppress automatic drops")

    foreman = GRAND_FOREMAN.read_text()
    require_text(
        foreman,
        (
            "[opnpc1,grandtree_foreman]",
            "Sadly his wife is no longer with us!",
            "He loves worm holes.",
            "Anita.",
            "[ai_queue3,grandtree_foreman]",
            "obj_add(npc_coord, bones, 1, ^lootdrop_duration);",
            "obj_add(npc_coord, grandtree_order, 1, ^lootdrop_duration);",
        ),
        "The Grand Tree Foreman routes",
    )

    pillars = GRAND_PILLARS.read_text()
    require_text(
        pillars,
        (
            "case grandtree_pillart : $expected = grandtree_twigt; $bit = 1;",
            "case grandtree_pillaru : $expected = grandtree_twigu; $bit = 2;",
            "case grandtree_pillarz : $expected = grandtree_twigz; $bit = 4;",
            "case grandtree_pillaro : $expected = grandtree_twigo; $bit = 8;",
            "%varp_torirs_grandtree_tuzo_mask = or(%varp_torirs_grandtree_tuzo_mask, $bit);",
            "if (%varp_torirs_grandtree_tuzo_mask = 15)",
            "%varp_grandtree = ^grandtree_unlocked_trapdoor;",
        ),
        "The Grand Tree TUZO gate",
    )
    require_text(_config(GRAND_VARP), ("[varp_torirs_grandtree_tuzo_mask]", "scope=temp"),
                 "The Grand Tree TUZO state")

    require_text(
        GRAND_ROOTS.read_text(),
        (
            "%varp_torirs_daconia_rock_root",
            "~obj_gettotal(grandtree_daconiarock) = 0",
            "inv_freespace(inv) = 0",
            "inv_add(inv, grandtree_daconiarock, 1);",
        ),
        "The Grand Tree Daconia root",
    )
    require_text(
        GRAND_KING.read_text(),
        (
            "%varp_torirs_daconia_rock_root = ~random_range(1, 15);",
            "stat_advance(agility, 79000);",
            "stat_advance(attack, 184000);",
            "stat_advance(magic, 21500);",
            "~quest_complete_rewards(quest_grandtree",
        ),
        "The Grand Tree finale",
    )

    require_text(
        _config(COMBAT_PARAM),
        ("[elemental_weakness]", "[elemental_weakness_percent]"),
        "elemental weakness params",
    )
    require_text(
        SPELL_CONSTANTS.read_text(),
        ("^element_air = 1", "^element_water = 2", "^element_earth = 3", "^element_fire = 4"),
        "elemental weakness constants",
    )
    magic = PLAYER_MAGIC.read_text()
    require_text(
        magic,
        (
            "[proc,magic_spell_base_maxhit]",
            "[proc,elemental_spell_element]",
            "^water_strike, ^water_bolt, ^water_blast, ^water_wave, ^water_surge",
            "[proc,npc_elemental_weakness]",
            "[proc,pvm_spell_hit_roll]",
            "$attack_roll = add($attack_roll, divide(multiply($attack_roll, $weakness), 100));",
            "def_int $base_maxhit = ~magic_spell_base_maxhit($spell_data);",
            "$maxhit = add($maxhit, divide(multiply($base_maxhit, $weakness), 100));",
        ),
        "elemental weakness combat mechanics",
    )
    require({"elemental_weakness", "elemental_weakness_percent"} <= our_names("param"),
            "elemental weakness params missing from pack/<rev>/param.names")


def check_underground_pass() -> None:
    encounter = UPASS.read_text()
    require_text(
        encounter,
        (
            "[mapzone,1_33_71]", "[mapzone,0_36_154]", "[mapzone,1_33_72]",
            "[proc,upass_spawn_paladins]", "0_37_151_56_57",
            "0_37_151_54_54", "0_37_151_58_54",
            "[proc,upass_paladin_supplies]", "inv_freespace(inv) < 7",
            "inv_add(inv, meat_pie, 2);", "inv_add(inv, bread, 2);",
            "inv_add(inv, stew, 1);", "inv_add(inv, 2dose1attack, 1);",
            "inv_add(inv, 2doseprayerrestore, 1);",
            "[proc,upass_paladin_drops_private]", "def_int $roll = random(128);",
            "[proc,upass_spawn_demons]", "1_33_71_10_18",
            "1_33_71_20_10", "1_33_71_22_21",
            "[proc,upass_demon_tick](namedobj $amulet)", "npc_sethuntmode(-1);",
            "npc_setops(29);", "0_36_154_52_55",
            "[proc,upass_spawn_temple_actors]", "1_33_72_21_39",
            "[ai_timer,ibanmonk]", "[ai_timer,upass_paladin1]",
        ),
        "Underground Pass encounter controller",
    )
    require(encounter.count("npc_setowner;") >= 8,
            "Underground Pass: every named encounter family must be owner-private")
    require(encounter.count("obj_add_private(") == 15,
            "Underground Pass: exact private paladin table drift")
    require("obj_add(" not in encounter,
            "Underground Pass: public encounter-controller ground item restored")

    obstacle = UPASS_OBSTACLES.read_text()
    require_text(obstacle, ("[mapzone,0_37_151]", "~upass_spawn_paladins;"),
                 "Underground Pass paladin map entry")

    static_actors = {
        line.split()[0]
        for path in UPASS_WORLD_SPAWNS
        for line in path.read_text().splitlines()
        if line.strip() and not line.lstrip().startswith(("//", "="))
    }
    for actor in (
        "upass_paladin1", "upass_paladin2", "upass_paladin3", "kalrag",
        "doomion", "holthion", "othainian", "ibanmonk", "iban",
    ):
        require(actor not in static_actors,
                f"Underground Pass: public static spawn restored for {actor}")

    npc = _config(UPASS_NPC)
    for actor, hp, attack, strength, defence, damage_type, attack_rate in (
        ("upass_paladin1", 57, 54, 54, 54, 1, 5),
        ("upass_paladin2", 57, 54, 54, 54, 1, 5),
        ("upass_paladin3", 57, 54, 54, 54, 1, 5),
        ("kalrag", 78, 78, 78, 78, 0, 4),
        ("ibanmonk", 20, 8, 8, 12, 2, 4),
        ("doomion", 87, 76, 78, 77, 1, 4),
        ("holthion", 87, 76, 78, 77, 1, 4),
        ("othainian", 87, 76, 78, 77, 1, 4),
    ):
        block = npc.split(f"[{actor}]", 1)[1].split("\n[", 1)[0]
        require_text(
            block,
            (f"hitpoints={hp}", f"attack={attack}", f"strength={strength}",
             f"defence={defence}", f"param=damagetype,{damage_type}",
             f"param=attackrate,{attack_rate}", "param=death_drop,null"),
            f"Underground Pass NPC {actor}",
        )
    # One npc per demon, as the cache has: a calmed demon keeps its type and
    # loses Attack through the visible-ops block, so no shell record exists.
    for actor in ("upass_doomion_safe", "upass_holthion_safe", "upass_othainian_safe"):
        require(f"[{actor}]" not in npc,
                f"Underground Pass: the invented shell {actor} is back")
        require(actor not in encounter,
                f"Underground Pass: the encounter controller names the shell {actor}")

    for script_path, actor, badge, respawn in (
        (UPASS_JERRO, "upass_paladin1", "paladinbadge1", "upass_respawn_paladin1"),
        (UPASS_CARL, "upass_paladin2", "paladinbadge2", "upass_respawn_paladin2"),
        (UPASS_HARRY, "upass_paladin3", "paladinbadge3", "upass_respawn_paladin3"),
    ):
        script = script_path.read_text()
        require_text(
            script,
            (f"[ai_queue3,{actor}]", "obj_add_private(npc_coord, bones, 1",
             f"~obj_gettotal({badge}) = 0", f"obj_add_private(npc_coord, {badge}, 1",
             "~upass_paladin_drops_private;", f"queue({respawn}, 100, 0);",
             "~upass_paladin_supplies;"),
            f"Underground Pass {actor}",
        )
        require("obj_add(" not in script, f"Underground Pass: {actor} public drop restored")

    demons = UPASS_DEMONS.read_text()
    require(demons.count("obj_add_private(npc_coord, vile_ashes, 1") == 3,
            "Underground Pass: every named demon must drop private vile ashes")
    require(demons.count("queue(upass_respawn_demons, 30, 0);") == 3,
            "Underground Pass: named demon respawn contract drift")
    for amulet in ("doomion_amulet", "holthion_amulet", "othainian_amulet"):
        require_text(demons, (f"~obj_gettotal({amulet}) = 0",
                              f"obj_add_private(npc_coord, {amulet}, 1"),
                     f"Underground Pass {amulet}")
    require("obj_add(" not in demons and " ashes," not in demons,
            "Underground Pass: public/regular demon ashes restored")

    kalrag = UPASS_KALRAG.read_text()
    require_text(
        kalrag,
        ("[ai_queue3,kalrag]", "~obj_gettotal(ibandoll) = 0", "player_lock();",
         "anim(human_stunned, 0);", "spotanim_pl(stunned, 124, 0);",
         "%varbit_upass_venom_on_doll = 1;", "queue(upass_respawn_kalrag, 50, 0);"),
        "Underground Pass Kalrag",
    )
    require("obj_add" not in kalrag, "Underground Pass: Kalrag must not drop loot")

    disciple = UPASS_DISCIPLE.read_text()
    require_text(
        disciple,
        ("obj_add_private(npc_coord, bones, 1", "obj_add_private(npc_coord, zamrobebottom, 1",
         "obj_add_private(npc_coord, zamrobetop, 1",
         "queue(upass_respawn_disciple, 250, npc_coord);"),
        "Underground Pass Disciple",
    )
    require("brokenibanstaff" not in disciple and "obj_add(" not in disciple,
            "Underground Pass: obsolete/public Disciple drop restored")

    cages = UPASS_CAGES.read_text()
    require_text(
        cages,
        ("inv_total(inv, ibandoll) > 0", "%varbit_upass_dove_on_doll = 1;",
         "%varbit_upass_shadow_on_doll = 1;", "inv_add(inv, ibansdove, 1);",
         "inv_add(inv, ibansshadow, 1);"),
        "Underground Pass doll auto-application",
    )
    tomb = UPASS_TOMB.read_text()
    require_text(tomb, ("%varbit_upass_ashes_on_doll = 1;", "inv_add(inv, ibanstaff, 1);",
                        "^iban_staff_max_charges", "%varp_upass = ^upass_defeated_iban;"),
                 "Underground Pass Iban finale")
    require("inv_add(inv, deathrune" not in tomb and "inv_add(inv, firerune" not in tomb,
            "Underground Pass: removed Iban rune bundle restored")

    iban = UPASS_IBAN.read_text()
    require_text(
        iban,
        ("def_player_uid $owner = uid;", "^upass_iban_temple_lower",
         "^upass_iban_temple_upper", "distance(coord, $bolt_coord) = 0",
         "damage($owner, hitsplat_damage, ~random_range(5, 8));",
         "p_teleport(^upass_iban_temple_entrance);"),
        "Underground Pass Iban hazard",
    )
    require("huntall(" not in iban, "Underground Pass: Iban hazard may not target another player")
    require_text(
        UPASS_CONSTANT.read_text(),
        ("^upass_iban_temple_lower", "^upass_iban_temple_upper",
         "^upass_iban_temple_entrance"),
        "Underground Pass Iban temple geometry",
    )

    bloodwell = UPASS_BLOODWELL.read_text()
    for badge, bit, coord_name in (
        ("paladinbadge1", "%varbit_upass_paladinbadge_1 = 1;", "0_37_151_56_57"),
        ("paladinbadge2", "%varbit_upass_paladinbadge_2 = 1;", "0_37_151_54_54"),
        ("paladinbadge3", "%varbit_upass_paladinbadge_3 = 1;", "0_37_151_58_54"),
    ):
        require_text(bloodwell, (f"case {badge} :", bit, coord_name, "npc_del;"),
                     f"Underground Pass well {badge}")
    well = UPASS_WELL.read_text()
    require("damage(" not in well,
            "Underground Pass: post-2019 orb-well damage restored")
    require_text(
        UPASS_KOFTIK.read_text(),
        ("case ^upass_complete :", "~obj_gettotal(ibanstaff) = 0",
         "~obj_gettotal(brokenibanstaff) = 0", "inv_add(inv, brokenibanstaff, 1);"),
        "Underground Pass broken staff replacement",
    )


def check_observatory_quest() -> None:
    npc = _config(OBS_NPC)
    require_text(
        npc,
        (
            "[goblin_guard]", "hitpoints=43", "attack=32", "strength=37",
            "defence=37", "magic=1", "ranged=1", "respawnrate=250",
            "param=attackrate,4", "param=damagetype,0", "param=stabattack,8",
            "param=slashattack,5", "param=strengthbonus,5",
            "param=huntrange,0", "param=death_drop,null",
        ),
        "Observatory Quest guard NPC",
    )

    guard = OBS_GUARD.read_text()
    require_text(
        guard,
        (
            "[opnpc1,qip_obs_goblin_guard]",
            # RSProx index 4412 [910]: the sleeper deleted, a goblin_guard added
            "npc_add($tile, goblin_guard, 500);",
            "npc_say(\"Oi, how dare you wake me up!\");",
            "[opnpc2,goblin_guard]", "[ai_queue3,goblin_guard]",
            "obj_add(npc_coord, bones, 1, ^lootdrop_duration);",
            "def_int $drop = random(128);", "if ($drop < 3)",
            "else if ($drop < 90)", "%varp_rag_quest = ^rag_collecting",
            "testbit(%varp_torirs_rag_submit, ^rag_bit_goblin) = ^false", "random(4)",
            "obj_add(npc_coord, rag_goblin_bone, 1, ^lootdrop_duration);",
            "random(35)", "arceuus_corpse_goblin", "random(64)",
            "trail_clue_beginner", "$easy_rate = 121;",
            "trail_clue_easy_simple001", "random(5000)",
            "champions_challenge_goblin",
        ),
        "Observatory Quest guard combat/drop table",
    )
    require("keep_key" not in guard,
            "Observatory Quest: guard must never drop the kitchen key")
    require("[ai_queue3,goblin_guard]" not in OBS_GENERIC_GOBLIN.read_text(),
            "Observatory Quest: generic goblin drop binding restored")

    dungeon = OBS_DUNGEON.read_text()
    require_text(
        dungeon,
        (
            "[oploc1,qip_obs_dungeon_chest_closed]",
            "[oploc1,qip_obs_dungeon_chest_closed2]",
            "[oploc1,qip_obs_dungeon_chest_closed3]",
            "~observatory_search_key_chest(0);",
            "~observatory_search_key_chest(1);",
            "~observatory_search_key_chest(2);",
            "%varbit_observatory_chestchoice ! $which",
            "~obj_gettotal(keep_key) > 0",
            "inv_add(inv, keep_key, 1);",
            "[oploc1,qip_obs_keep_chest_open]",
            "[proc,observatory_spider_chest_seen]()(boolean)",
            "npc_add(map_findsquare(coord, 1, 1, ^map_findsquare_lineofwalk), poisonspider, 1000);",
            "[oploc1,opendungeonchest]", "inv_add(inv, 1doseantipoison, 1);",
            "[oploc1,keepgate_closed]", "[oploc1,keepgate_closed_left]",
            # RSProx index 4412 [994..998]: the key unlocks it for good, a walk-through
            "%varbit_observatory_gatelock = 1;",
            "npc_find(loc_coord, qip_obs_goblin_guard, 8, 0)",
            "[proc,observatory_kitchen_gate_pass]",
            "[oploc1,qip_obs_dungeon_stove_top_multi]",
            "%varbit_observatory_mould_pres = 1",
            "inv_add(inv, lens_mould, 1);",
            "[opheld5,keep_key]", "[opheld5,lens_mould]", "[opheld5,lens]",
            "%varbit_observatory_mould_pres = 0;",
        ),
        "Observatory Quest dungeon route",
    )
    for coord in (
        "0_36_146_31_30", "0_36_146_22_16", "0_36_146_8_56",
        "0_36_146_6_30", "0_36_146_44_39", "0_36_146_29_61",
        "0_36_146_52_36",
    ):
        require(dungeon.count(coord) == 2,
                f"Observatory Quest: spider chest mapping drift at {coord}")
    for seen in range(1, 8):
        require_text(dungeon, (f"%{VAR_NAMES[f'observatory_chest{seen}_seen']} = 1",),
                     f"Observatory Quest spider chest {seen}")
    require("npc_findhero" not in dungeon and "ai_queue3,goblin_guard" not in dungeon,
            "Observatory Quest: gate route was coupled to killing the guard")

    professor = OBS_PROFESSOR.read_text()
    require_text(
        professor,
        (
            "%varbit_observatory_chestchoice = random(3);",
            "%varbit_observatory_gatelock = 0;", "%varbit_observatory_chest1_seen = 0;",
            "%varbit_observatory_chest7_seen = 0;", "%varbit_observatory_mould_pres = 0;",
        ),
        "Observatory Quest player-random initialization",
    )
    glass = OBS_GLASS.read_text()
    require_text(
        glass,
        (
            "[opheldu,lens_mould]", "[proc,observatory_cast_lens]",
            "%varp_itgronigen ! ^itgronigen_given_mould", "stat(crafting) < 10",
            "inv_del(inv, molten_glass, 1);", "mat2cost = No",
            "inv_add(inv, lens, 1);",
        ),
        "Observatory Quest lens recipe",
    )

    world_actors = {
        line.split()[0]
        for line in OBS_WORLD_SPAWN.read_text().splitlines()
        if line.strip() and not line.lstrip().startswith(("//", "="))
    }
    require("qip_obs_goblin_guard" in world_actors,
            "Observatory Quest: sleeping guard map spawn missing")
    require("goblin_guard" not in world_actors,
            "Observatory Quest: awake guard must be a temporary retype")


def check_tourist_trap() -> None:
    captain = TOURIST_CAPTAIN.read_text()
    require_text(
        captain,
        (
            "[opnpc1,desertminingcaptain]",
            "%varp_desertrescue = ^desertrescue_approached_captain;",
            "It's a funny captain who can't fight his own battles!",
            "[label,desertrescue_captain_begin_duel]",
            "%varp_torirs_desertrescue_captain_duel = 1;",
            "~npc_retaliate(0);",
            "[opnpc2,desertminingcaptain]",
            "[apnpc2,desertminingcaptain]",
            "[label,desertrescue_captain_attack_warning]",
            "npc_setmode(playerescape);",
            "[label,desertrescue_captain_randompunish]",
            "getbit_range(%varp_torirs_desertrescue_map_mechanisms, 0, 1)",
            "setbit_range_toint(%varp_torirs_desertrescue_map_mechanisms, $next_stage, 0, 1);",
            "~desertrescue_find_camp_merc(coord, 7, 0)",
            "pretends to start hitting you.",
            "gives you a sharp kick.",
            "damage(uid, hitsplat_damage, 1);",
            "~objbox(bronze_scimitar,",
            "Okay men, we need to teach this person a thing or two",
            "~desertrescue_dump_in_desert;",
            "~mercenary_attack;",
            "[label,desertrescue_captain_you_there]",
            "[opnpc3,desertminingcaptain]",
            "[ai_queue3,desertminingcaptain]",
            "if (npc_findhero = ^false)",
            "obj_add_private(npc_coord, bones, 1",
            "%varp_desertrescue = ^desertrescue_killed_capt;",
            "inv_total(bank, metal_key) > 0",
            "inv_add(inv, metal_key, 1);",
            "obj_add_private(npc_coord, metal_key, 1",
        ),
        "The Tourist Trap captain",
    )
    # seam23: LostCity [label,mercenary_capt_randompunish] -- four escalating
    # responses keyed on map_mechanisms bits 0-1, one kick of damage (stage 1),
    # the desert dump only at stage 3 -- replaced the port's single
    # four-hit arrest. Every insult reaches it; a direct Attack is
    # ~mercenary_capt_attack's ~mercenary_attack, never the ladder.
    require("[label,desertrescue_captain_arrest]" not in captain,
            "The Tourist Trap: the four-hit arrest replaced every insult response again")
    require(captain.count("damage(uid, hitsplat_damage, 1);") == 1,
            "The Tourist Trap: randompunish deals exactly one kick (stage 1)")
    require(captain.count("@desertrescue_captain_randompunish;") == 4,
            "The Tourist Trap: ugly, sand-in-ears, scare and the fist/sorry pair must each reach randompunish")
    require(captain.count("~desertrescue_dump_in_desert;") == 1,
            "The Tourist Trap: only randompunish stage 3 dumps the player in the desert")
    require("inv_total(worn" not in captain,
            "The Tourist Trap: equipment restriction restored to the duel")
    require("gosub(npc_death)" not in captain,
            "The Tourist Trap: obsolete double NPC-death dispatch restored")

    npc = _config(TOURIST_NPC)
    require_text(
        npc,
        (
            "[desertminingcaptain]", "hitpoints=80", "attack=32",
            "strength=29", "defence=32", "respawnrate=25",
            "param=attackrate,4", "param=damagetype,1",
            "param=slashattack,9", "param=strengthbonus,14",
            "param=stabdefence,17", "param=slashdefence,15",
            "param=crushdefence,19", "param=magicdefence,-3",
            "param=rangedefence,19", "param=death_drop,null",
        ),
        "The Tourist Trap captain NPC",
    )
    require_text(
        _config(TOURIST_VARP),
        ("[varp_torirs_desertrescue_captain_duel]", "scope=temp"),
        "The Tourist Trap duel state",
    )
    require("[ai_queue3,desertminingcaptain]" not in TOURIST_GENERIC_DROP.read_text(),
            "The Tourist Trap: duplicate generic captain death hook restored")

    gate = TOURIST_GATE.read_text()
    require_text(
        gate,
        (
            "[oploc2,miningcampgateclosedl]",
            "[oploc2,miningcampgateclosedr]",
            "[oploc1,miningcampgateclosedl]",
            "[oploc1,miningcampgateclosedr]",
            "[oplocu,miningcampgateclosedl]",
            "[oplocu,miningcampgateclosedr]",
            "[proc,desertrescue_player_wearing_armour]()(boolean)",
            "[proc,desertrescue_obj_is_armour](obj $obj)(boolean)",
            "[proc,desertrescue_forbidden_camp_equipment]()(boolean)",
            "oc_category($weapon) ! weapon_pickaxe",
            "[proc,desertrescue_open_camp_gate](int $side)",
            "inv_total(inv, metal_key) < 1",
            "%varp_desertrescue = ^desertrescue_entered_camp;",
            "~desertrescue_pass_camp_gate($entering);",
            "[proc,desertrescue_pass_camp_gate](boolean $entering)",
            "[timer,desertrescue_mercenary_check]",
            "[label,desertrescue_camp_jail]",
        ),
        "The Tourist Trap camp gate",
    )


def check_watchtower() -> None:
    npc = _config(WATCH_NPC)
    require_text(
        npc,
        (
            "[gorad]", "hitpoints=80", "attack=54", "strength=54",
            "defence=54", "magic=1", "ranged=1", "respawnrate=30",
            "param=attackrate,4", "param=damagetype,2",
            "param=crushattack,8", "param=strengthbonus,6",
            "param=stabdefence,15", "param=slashdefence,27",
            "param=crushdefence,21", "param=magicdefence,0",
            "param=rangedefence,0", "param=death_drop,null",
        ),
        "Watchtower Gorad NPC",
    )

    gorad = WATCH_GORAD.read_text()
    require_text(
        gorad,
        (
            "[opnpc1,gorad]",
            "getbit_range(%varp_torirs_itwatchtower_bits, ^itwatchtower_spoken_grew, ^itwatchtower_helped_grew) = 1",
            "[opnpc2,gorad]", "@player_combat_start;",
            "[proc,watchtower_gorad_needed]()(boolean)",
            "%varbit_watchtower_tooth_got = 0",
            "[ai_queue3,gorad]", "if (npc_findhero = ^false)",
            "obj_add_private(npc_coord, big_bones, 1",
            "if (random(128) < 19)", "~watchtower_gorad_uncommon_seed;",
            "if (random(30) = 0)", "arceuus_corpse_ogre",
            "if (random(400) = 0)", "dorgesh_construction_bone",
            "if (random(10025) < 2)", "dorgesh_construction_bone_curved",
            # RSProx 4527 rebuild (OSRS-Content 1bedd7ad58): the tooth is
            # gated on its own varbit, queued two ticks after the death.
            "queue(defeat_gorad, 2, 0);", "[queue,defeat_gorad]",
            "if (~watchtower_gorad_needed = false)",
            "%varbit_watchtower_tooth_got = 1;", "inv_freespace(inv) = 0",
            "inv_add(inv, ogretooth, 1);",
            "[proc,watchtower_gorad_uncommon_seed]()(namedobj, int)",
            "def_int $seed = random(1048);", "if ($seed < 137)",
            "else if ($seed < 1045)", "return(torstol_seed, 1);",
        ),
        "Watchtower Gorad encounter",
    )
    require(len(re.findall(r"return\([a-z_]+_seed, \d+\)", gorad)) == 25,
            "Watchtower: exact uncommon-seed table must retain all 25 outcomes")
    require("obj_add(npc_coord" not in gorad,
            "Watchtower: Gorad drops must remain owner-private")
    require("obj_add_private(npc_coord, ogretooth" not in gorad,
            "Watchtower: quest tooth must remain a direct inventory reward")
    require("%varp_itwatchtower < ^itwatchtower_given_relic" not in gorad,
            "Watchtower: broad legacy tooth eligibility restored")
    require("rag_ogre_bone" not in gorad,
            "Watchtower: ogre ribs must wait for Rag and Bone Man II state")

    grew = WATCH_GREW.read_text()
    require_text(
        grew,
        (
            "[opnpc1,grew]", "[label,grew_spoken]", "[opnpcu,grew]",
            "getbit_range(%varp_torirs_itwatchtower_bits, ^itwatchtower_spoken_grew, ^itwatchtower_helped_grew) = 1",
            "inv_total(inv, ogretooth) < 1",
            "last_useitem = ogretooth",
            "setbit_range_toint(%varp_torirs_itwatchtower_bits, 2, ^itwatchtower_spoken_grew, ^itwatchtower_helped_grew)",
            "inv_del(inv, ogretooth, 1);", "inv_add(inv, relicpart2, 1);",
            "inv_add(inv, powering_crystal1, 1);",
        ),
        "Watchtower Grew tooth exchange",
    )


def check_legends_quest() -> None:
    npc = _config(LEGENDS_NPC)
    require_text(
        npc,
        (
            "[nezikchened]", "hitpoints=150", "attack=165", "strength=168",
            "defence=167", "magic=160", "ranged=160", "respawnrate=500",
            "param=attackrate,5", "param=damagetype,1",
            "param=magic_maxhit,18", "param=death_drop,null",
        ),
        "Legends' Quest Nezikchened NPC",
    )

    nezi = LEGENDS_NEZI.read_text()
    require_text(
        nezi,
        (
            "[opnpc2,nezikchened]", "[apnpc2,nezikchened]",
            "[ai_opplayer2,nezikchened]", "[ai_applayer2,nezikchened]",
            "~npc_cast_spell_with_forced_max_hit(^fire_blast, 5, 18);",
            "[proc,legends_nezikchened_dagger_attack]()(boolean)",
            "random(10) ! 0", "stat_random(agility, 0, 254)",
            "max(divide(stat(hitpoints), 4), 1)",
            "[ai_queue3,nezikchened]", "if (npc_findhero = ^false)",
            "%varp_legendsquest = ^legends_defeated_nezikchened_fire;",
            "damage(uid, hitsplat_damage, randominc(20));",
            "%varp_legendsquest = ^legends_defeated_nezikchened_water;",
            "%varp_legendsquest = ^legends_defeated_nezikchened_final;",
            "[label,summon_nezi_part3]", "[label,legends_nezi_summon_ancient_hero]",
            "npc_add(map_findsquare(coord, 1, 2, ^map_findsquare_lineofwalk), san_tojalon, 500);",
            "npc_add(map_findsquare(coord, 1, 2, ^map_findsquare_lineofwalk), irvig_senay, 500);",
            "npc_add(map_findsquare(coord, 1, 2, ^map_findsquare_lineofwalk), ranalph_devere, 500);",
            "npc_add(map_findsquare(coord, 1, 3, ^map_findsquare_lineofwalk), nezikchened, 500);",
            "stat_sub(prayer, 0, 75);",
        ),
        "Legends' Quest Nezikchened phases",
    )
    # One npc_setowner per npc_add: the first defeat no longer spawns a second Ungadulu
    # (LostCity nezikchened.rs2 [queue,nezikchened_defeat] spawns none), so the count is 4.
    require(nezi.count("npc_add(") >= 4 and nezi.count("npc_setowner;") == nezi.count("npc_add("),
            "Legends' Quest: every dynamic Nezikchened/hero spawn must be owner-private")
    require("obj_add(" not in nezi and "obj_add_private(" not in nezi,
            "Legends' Quest: Nezikchened must remain no-loot")

    # LostCity quest_legends/scripts/ungadulu.rs2 [opnpcu,ungadulu_good]: the
    # Book of Binding used on Ungadulu summons the first Nezikchened.
    ungadulu = LEGENDS_UNGADULU.read_text()
    require_text(
        ungadulu,
        (
            "[opnpcu,ungadulu_good]", "last_useitem = book_of_binding",
            "%varp_legendsquest = ^legends_summoned_nezikchened_fire;",
            "npc_add(map_findsquare(coord, 1, 2, ^map_findsquare_lineofwalk), nezikchened, 500);",
            "npc_setowner;", "stat_sub(prayer, 0, 90);",
        ),
        "Legends' Quest Ungadulu summons Nezikchened",
    )

    # LostCity quest_legends.rs2 :1094-1300 (the Yommi tree), split out here.
    yommi = LEGENDS_YOMMI.read_text()
    require_text(
        yommi,
        (
            "[oplocu,fertilesoil]", "last_useitem ! yommiseeds_germ",
            "stat(herblore) < 45", "stat(woodcutting) < 50",
            "%varp_legendsquest < ^legends_sacred_water_collected",
            "[oplocu,yommitree_sapling]", "[oplocu,yommitree_adult]",
            "[oplocu,yommitree_felled]", "[oplocu,yommitree_trimmed]",
            "[oploc1,yommitree_totem]", "[proc,legends_yommi_axe](obj $axe)(boolean)",
            "rune_axe, dragon_axe", "[proc,legends_get_yommi_planter]()(player_uid)",
            "[proc,legends_set_yommi_planter]", "random(10)",
            "inv_add(inv, magic_logs, 1);",
        ),
        "Legends' Quest Yommi route",
    )
    require(yommi.count("world_delay(49);") == 5,
            "Legends' Quest: all five timed Yommi rot windows must remain")

    echned = LEGENDS_ECHNED.read_text()
    require_text(
        echned,
        (
            "[opheld1,holyforce]", "[label,legends_use_holy_force]",
            "stat_sub(prayer, divide(stat(prayer), 2), 0);",
            "npc_statsub(magic, 0, 50);", "[label,summon_nezi_dagger]",
            "stat_sub(prayer, min(18, stat(prayer)), 0);", "npc_setowner;",
        ),
        "Legends' Quest second-route split",
    )

    # LostCity book_of_binding.rs2 [label,enchant_vials]: 5 Prayer and 5 Magic
    # per vial, the 1/2/N count menu.
    book = LEGENDS_BOOK.read_text()
    require_text(
        book,
        (
            "[opheldu,book_of_binding]", "last_useitem ! vial_empty",
            "stat(magic) < 10", "stat(prayer) < 10",
            "stat_sub(prayer, calc(5 * $count), 0);", "stat_sub(magic, calc(5 * $count), 0);",
            "inv_del(inv, vial_empty, $count);", "inv_add(inv, vial_enchanted, $count);",
        ),
        "Legends' Quest enchanted-vial recipe",
    )

    # LostCity quest_legends.rs2 [opheldu,goldbowlbless_pure] and
    # [oplocu,lg_ord_totem_pole].
    quest = LEGENDS_QUEST.read_text()
    require_text(
        quest,
        (
            "[oplocu,lg_ord_totem_pole]", "last_useitem = thtotempole",
            "@summon_nezi_part3;", "%varp_legendsquest = ^legends_replaced_totem;",
            "npc_setowner;", "[opheldu,goldbowlbless_pure]",
            "getbit_range(%varp_torirs_legends_bits, ^legends_golden_bowl_uses_start, ^legends_golden_bowl_uses_end)",
            "inv_add(inv, holy_water, 1);", "if ($bowl_uses >= 9)",
        ),
        "Legends' Quest bowl and final totem",
    )

    gujuo = LEGENDS_GUJUO.read_text()
    require_text(gujuo, ("thtotempolegift",), "Legends' Quest Gujuo's totem gift")

    boulder = LEGENDS_BOULDER.read_text()
    require_text(
        boulder,
        (
            "[oplocu,lgwaterpool]", "last_useitem = goldbowlbless_empty",
            "%varp_legendsquest = ^legends_sacred_water_collected;",
            "last_useitem = vial_enchanted", "inv_add(inv, holy_water, 1);",
        ),
        "Legends' Quest deep sacred-water source",
    )

    vars_text = _config(LEGENDS_VARS)
    for spot in range(1, 7):
        require_text(vars_text, (f"[yommi_spot{spot}]", "type=player_uid"),
                     f"Legends' Quest Yommi plot {spot}")

    for path, crystal, bit in zip(
        LEGENDS_HEROES,
        ("heartcrystal_sectiona", "heartcrystal_sectionb", "heartcrystal_sectionc"),
        ("legends_defeated_san_final", "legends_defeated_irvig_final", "legends_defeated_ranalph_final"),
    ):
        hero = path.read_text()
        require_text(hero, ("if (npc_findhero = ^false)", f"^{bit}",
                            f"inv_add(inv, {crystal}, 1);", "@summon_nezi_part3;"),
                     f"Legends' Quest hero {path.stem}")

    ranged = PLAYER_RANGED.read_text()
    require_text(
        ranged,
        (
            "$rhand = holy_water & npc_type = nezikchened & $hit = true",
            "oc_param(holy_water, rangebonus_ammo)",
            "multiply($holy_base, 16)", "add(divide(multiply($holy_base, 16), 10), 5)",
            "npc_statsub(defence, 0, 5);",
            "%varp_torirs_legends_nezikchened_holy_water = 2;",
        ),
        "Legends' Quest Holy Water combat formula",
    )

    require_text(
        _config(LEGENDS_VARP),
        ("[varp_torirs_legends_nezikchened_dagger_used]", "[varp_torirs_legends_nezikchened_holy_water]"),
        "Legends' Quest attempt state",
    )


def check_big_chompy() -> None:
    npc = _config(CHOMPY_NPC)
    require_text(
        npc,
        (
            "[chompybird]", "hitpoints=10", "attack=5", "strength=5",
            "defence=3", "magic=0", "ranged=0", "respawnrate=500",
            "param=attackrate,0", "param=death_drop,null",
            "[chompybird_dead]",
        ),
        "Big Chompy Bird Hunting NPC config",
    )

    bait = CHOMPY_BAIT.read_text()
    require_text(
        bait,
        (
            "[opheld1,bloated_toad]", "npc_findexact(coord, bloated_toad)",
            "npc_add(coord, bloated_toad, 101);", "npc_setowner;",
            "%chompy_baiter = $baiter;", "npc_queue(4, 0, 25);",
            "[ai_queue4,bloated_toad]", "last_int = 3 | last_int = 13",
            "random(5) = 1", "npc_queue(4, $next_state, 25);",
            "~spawn_chompy_bird($bait_coord, $baiter, $toad);",
            "damage(uid, hitsplat_damage, add(random(2), 1));",
        ),
        "Big Chompy Bird Hunting bait cycle",
    )
    require("[proc,spawn_chompy_bird]" not in bait,
            "Big Chompy Bird Hunting: obsolete thin bird spawn restored")

    bird = CHOMPY_BIRD.read_text()
    require_text(
        bird,
        (
            # RSProx 4503 rebuild (OSRS-Content 203c539126): the bird is sent
            # at its own toad by uid, Rantz misses two ticks after the bite,
            # and the dead bird turns into the carcass in its own slot.
            "[proc,spawn_chompy_bird](coord $bait, player_uid $baiter, npc_uid $toad)",
            "map_findsquare($bait, 3, 10, ^map_findsquare_lineofsight)",
            "npc_add($spawn, chompybird, 300);", "npc_setowner;",
            "queue(chompy_rantz_missed, 2, 0);",
            "[ai_queue4,chompybird]", "npc_finduid(%chompy_target_toad)",
            "[ai_timer,chompybird]", "if (npc_hastarget = true)",
            "npc_setmode(playerescape);",
            "[apnpc5,chompybird]", "[opnpc5,chompybird]",
            "$bow ! ogre_bow & $bow ! zogre_bow",
            "[proc,chompy_valid_ammo](obj $ammo)(boolean)",
            "multiply(add(stat(ranged), 10), add(oc_param($ammo, rangebonus_ammo), 64))",
            "~player_hit_npc_prepare($damage, $hit);",
            "~player_ranged_use_weapon($bow, $ammo)",
            "[ai_queue3,chompybird]", "queue(chompybird_kill, 0, 0);",
            "npc_changetype(chompybird_dead, ^max_32bit_int);", "[queue,chompybird_kill]",
            "%varp_chompybird = ^chompybird_player_killed_chompy;",
            "[opnpc4,chompybird_dead]", "add(random(21), 10)",
            "obj_add_private(npc_coord, raw_chompy, 1",
            "obj_add_private(npc_coord, bones, 1",
        ),
        "Big Chompy Bird Hunting bird/corpse cycle",
    )
    require("gosub(npc_death)" not in bird,
            "Big Chompy Bird Hunting: generic bird drop hook restored")
    # One owner for both: the carcass is the bird's own npc, changed type.
    require(bird.count("npc_setowner;") == 1 and "npc_add($death" not in bird,
            "Big Chompy Bird Hunting: bird and corpse must remain owner-private")

    rantz = CHOMPY_RANTZ.read_text()
    require_text(
        rantz,
        (
            "[proc,chompy_rantz_dialogue]", "inv_total(inv, ogre_arrow) < 6",
            "inv_del(inv, ogre_arrow, 6);",
            "%varp_chompybird = ^chompybird_given_arrows;",
            "%varp_chompybird = ^chompybird_shown_toad;",
            "%varp_chompybird = ^chompybird_rantz_gave_player_bow;",
            "%varp_chompybird = ^chompybird_told_to_cook_chompy;",
            "[opnpcu,rantz]", "[label,hand_chompy_to_rantz]",
            "inv_del(inv, cooked_s_chompy, 1);",
            "[queue,quest_chompybird_complete]",
            "stat_advance(fletching, 2620);", "stat_advance(cooking, 14700);",
            "stat_advance(ranged, 7350);",
            "~quest_complete_rewards(quest_bigchompybirdhunting",
        ),
        "Big Chompy Bird Hunting Rantz route",
    )
    require_text(
        OSF_RELAY.read_text(),
        ("[opnpc1,rantz]", "~rfd_ogre_rantz_dialogue;", "~chompy_rantz_dialogue;"),
        "Big Chompy Bird Hunting shared Rantz dispatcher",
    )

    recipe = CHOMPY_RECIPE.read_text()
    require_text(
        recipe,
        (
            "[oplocu,chompybird_spitroast_empty]", "stat(cooking) < 30",
            "[label,cook_chompy_quest]",
            "^chompybird_varbit_bugs_flavour_start",
            "^chompybird_varbit_fycie_flavour_start",
            "def_obj $rantz_item = potato;", "$rantz_item = onion;",
            "$bugs_item = cabbage;", "$fycie_item = doogleleaves;",
            "stat_random(cooking, 200, 255)", "inv_add(inv, ruined_chompy, 1);",
            "inv_add(inv, cooked_s_chompy, 1);",
            "%varp_chompybird = ^chompybird_chompy_cooked;",
        ),
        "Big Chompy Bird Hunting spit recipe",
    )

    require_text(
        CHOMPY_ARROWS.read_text(),
        ("[opheldu,wolf_bones]", "[label,make_ogre_arrows]",
         "%varp_torirs_chompybird_kills = setbit(%varp_torirs_chompybird_kills, ^chompybird_varbit_made_arrows);"),
        "Big Chompy Bird Hunting arrow recipe",
    )
    require_text(CHOMPY_CHEST.read_text(),
                 ("[oploc1,chompybird_chest]", "inv_add(inv, empty_ogre_bellows, 1);"),
                 "Big Chompy Bird Hunting bellows chest")
    require_text(CHOMPY_TOAD.read_text(),
                 ("[opnpcu,toad]", "inv_total(inv, bloated_toad) >= 3",
                  "~reduce_ogre_bellows($used_bellow);"),
                 "Big Chompy Bird Hunting toad inflation")
    require_text(CHOMPY_CAVES.read_text(),
                 ("[oplocu,swampbubbles]", "[oplocu,swampbubbles_swamp]",
                  "inv_add(inv, filled_ogre_bellow3, 1);"),
                 "Big Chompy Bird Hunting swamp gas")
    require_text(_config(CHOMPY_VARN),
                 ("[chompy_baiter]", "type=player_uid", "[chompy_target_toad]", "type=npc_uid"),
                 "Big Chompy Bird Hunting actor state")


def check_elemental_workshops() -> None:
    npc = _config(ELEM1_NPC)
    require_text(
        npc,
        (
            "[elem1_qip_earth_elemental_rock_version]", "hitpoints=35",
            "attack=20", "strength=35", "defence=35", "magic=10",
            "ranged=30", "param=attackrate,6",
            "param=death_drop,elem1_qip_rockremains",
        ),
        "Elemental Workshop mined Earth elemental config",
    )

    gather = ELEM_GATHER.read_text()
    require_text(
        gather,
        (
            "[opnpc1,elem1_qip_earth_elemental_rock_version_rock]",
            "stat(mining) < 20", "~pickaxe_checker;",
            "npc_add(npc_coord, elem1_qip_earth_elemental_rock_version, 500);",
            "npc_setowner;", "~npc_retaliate(0);",
            "[oplocu,elemental_workshop_furnace_out]",
            "[oplocu,elemental_workshop_furnace_lit]",
            "~elem1_furnace(last_useitem);",
        ),
        "Elemental Workshop rock activation and shared furnace",
    )
    require(gather.count("npc_setowner;") == 1,
            "Elemental Workshop: mined elemental must have one owner assignment")

    drops = ELEM1_DROPS.read_text()
    ore_drop = drops.split("[ai_queue3,elem1_qip_earth_elemental_rock_version]", 1)[1]
    ore_drop = ore_drop.split("[ai_queue3,elemental_earth]", 1)[0]
    require_text(
        ore_drop,
        (
            "npc_findhero = ^false", "obj_add_private(npc_coord, elem1_qip_rockremains, 1",
            "obj_add_private(npc_coord, elemental_workshop_ore, 1",
        ),
        "Elemental Workshop guaranteed private ore drop",
    )
    require("obj_add(" not in ore_drop,
            "Elemental Workshop: mined elemental restored a public drop")

    book = ELEM1_BOOK.read_text()
    require_text(
        book,
        (
            "inv_del(inv, elemental_workshop_shield_book, 1);",
            "inv_add(inv, elemental_workshop_shield_book_slashed, 1);",
            "inv_add(inv, elemental_workshop_key, 1);",
            "[opheld1,elemental_workshop_shield_book_slashed]",
        ),
        "Elemental Workshop battered/slashed book",
    )

    core = ELEM1_CORE.read_text()
    require_text(
        core,
        (
            "[oploc1,elemental_workshop_bookcase]",
            "[oploc1,elemental_workshop_valve_1_red]",
            "coordx(loc_coord) > 2719", "%varbit_elemental_workshop_gate2 =",
            "[oploc1,elemental_workshop_water_lever]",
            "%varbit_elemental_workshop_gate1 = 1 & %varbit_elemental_workshop_gate2 = 1",
            "[oploc1,elemental_workshop_bellows_noanim]",
            "stat(crafting) < 20", "inv_del(inv, thread, 1);",
            "inv_del(inv, leather, 1);", "[oploc1,elemental_workshop_air_lever]",
            "[oploc1,elemental_workshop_box_1]",
            "[oplocu,elemental_workshop_trough_1]",
            "[oplocu,elemental_workshop_trough_5]",
            "[proc,elem1_furnace](obj $used)", "inv_del(inv, coal, 4);",
            "inv_add(inv, elemental_workshop_bar, 1);",
            "[proc,elem1_make_shield]", "inv_add(inv, elemental_shield, 1);",
            "%varbit_elemental_workshop_finished = 1;",
            "stat_advance(crafting, 50000);", "stat_advance(smithing, 50000);",
            "~quest_complete_rewards(quest_elementalworkshop1",
        ),
        "Elemental Workshop I machinery and reward",
    )

    helm = ELEM2_HELM.read_text()
    require_text(
        helm,
        (
            "[oploc1,elem_extractor_hat]", "stat(magic) < 20",
            "stat_sub(magic, 20, 0);", "[oplocu,elemental_workshop_workbench]",
            "~elem1_make_shield;", "inv_add(inv, elem_mind_helm, 1);",
            "inv_add(inv, elemental_mind_shield, 1);", "~elem2_finish;",
        ),
        "Elemental Workshop II extractor and equipment selection",
    )
    require_text(
        ELEM2_REPAIR.read_text(),
        (
            "[oploc1,elem2_maintenance_book_crate]", "[proc,elem2_make_claw]",
            "[oploc1,elem2_press_junction_box]", "[oplocu,elemental_piping_blue_broken]",
            "[oplocu,elem2_wind_pin_high]", "[oplocu,elem2_wind_pin_low]",
            "[oplocu,elem2_wind_pin_left]",
        ),
        "Elemental Workshop II repairs",
    )
    require_text(
        ELEM2_PRIMING.read_text(),
        (
            "[opnpcu,elem2_cart_npc]", "[oploc1,elem2_lever_3way]",
            "[oploc1,elem2_earth_lever_1]", "[oploc1,elem2_water_lever]",
            "[oploc1,elem2_corkscrew]", "[oploc1,elem2_valve_1]",
            "[oploc1,elem2_valve_2]", "[oploc1,elem2_air_lever]",
            "inv_add(inv, elem_primed_bar, 1);",
        ),
        "Elemental Workshop II priming state machine",
    )
    require_text(
        ELEM2_SHARED.read_text(),
        ("stat_advance(smithing, ^elem2_reward_smithing_xp);",
         "stat_advance(crafting, ^elem2_reward_crafting_xp);",
         "~quest_complete_rewards(quest_elementalworkshop2", "elem_mind_helm"),
        "Elemental Workshop II reward",
    )


def check_nature_spirit() -> None:
    npc = _config(NATURE_NPC)
    for ghast in ("ghast_invis", "ghast_vis"):
        block = npc.split(f"[{ghast}]", 1)[1]
        if ghast == "ghast_invis":
            block = block.split("[ghast_vis]", 1)[0]
        require_text(
            block,
            (
                "hitpoints=45", "attack=22", "strength=22", "defence=18",
                "magic=1", "ranged=1", "respawnrate=40",
                "param=attackrate,4", "param=damagetype,0",
                "param=elemental_weakness,^element_air",
                "param=elemental_weakness_percent,25", "param=death_drop,null",
            ),
            f"Nature Spirit {ghast} config",
        )
        if ghast == "ghast_invis":
            # The engine reads only `huntmode=aggressive`; LostCity's
            # `aggressive_melee` names a hunt config here does not have and
            # parsed to HUNT_NONE, so no ghast ever attacked (2026-09-29).
            require_text(
                block, ("huntmode=aggressive\n", "param=huntrange,5"),
                "Nature Spirit ghast_invis aggression",
            )

    ghast = NATURE_GHAST.read_text()
    require_text(
        ghast,
        (
            "add(%varp_torirs_ghast_delay, 26) > map_clock", "def_int $rand = random(10);",
            "if ($rand < 3)", "~random_range(1, 3)",
            "[opnpcu,ghast_invis]", "~player_in_combat_check = false",
            "inv_del(inv, druid_pouch, 1);", "inv_add(inv, druid_pouch_empty, 1);",
            "npc_changetype(ghast_vis, 500);", "npc_setmode(opplayer2);",
            "[ai_timer,ghast_vis]", "npc_changetype(ghast_invis, 500);",
        ),
        "Nature Spirit ghast reveal cycle",
    )
    require("npc_setowner" not in ghast,
            "Nature Spirit: ordinary ghasts must remain public")
    require_text(
        ghast,
        (
            "obj_add(npc_coord, bones, 1, ^lootdrop_duration);",
            "def_int $random = random(128);", "$random < 47",
            "obj_add(npc_coord, ~randomherb, ^lootdrop_duration);",
            "$random < 125", "obj_add(npc_coord, ~randomjewel, ^lootdrop_duration);",
            "stat_advance(prayer, 300);",
            "%varp_druidspirit = ^druidspirit_killed_ghast1;",
            "%varp_druidspirit = ^druidspirit_killed_ghast2;",
            "%varp_druidspirit = ^druidspirit_killed_ghast3;",
            # npc_findhero reads the active npc, which npc_del removes: asked
            # after the removal it aborted the death queue (2026-09-29).
            "def_int $hero = npc_findhero;", "if ($hero = ^false)",
        ),
        "Nature Spirit public loot and exact kill credit",
    )
    require_text(
        ghast,
        (
            "[proc,ghast_check_food]()(boolean)",
            "inv_setslot(inv, $slot, rotten_food, 1);",
            "oc_category($consumable) = pies", "inv_add(inv, piedish, 1);",
            "oc_category($slotobj) = cooked_meat",
            "oc_category($slotobj) = cooked_fish",
            "oc_category($slotobj) = misc_food",
            "oc_category($slotobj) = pies",
            "oc_category($slotobj) = pizzas",
            "oc_category($slotobj) = filled_potatoes",
        ),
        "Nature Spirit rotten-food coverage",
    )

    core = NATURE_CORE.read_text()
    require_text(
        core,
        (
            "[opheld3,silver_sickle_blessed]", "~random_range(1, 7)",
            "stat_sub(prayer, $pray_pts, 0);",
            "[label,druid_pouch_fill](int $empty_pouch)",
            "min(sub(3, $total_count), inv_total(inv, mortmyrepear))",
            "multiply(3, $count)", "inv_total(inv, mortmyrebuddingstem)",
            "multiply(2, $count)", "inv_total(inv, mortmyremushroom)",
            "if ($total_count = 3)", "inv_add(inv, druid_pouch, $pts);",
            "[oplocu,stonedisc_ds_nature]", "[oplocu,stonedisc_ds_spirit]",
            "[oploc1,druidic_spirit_grotto_naturealtar]",
            "stat_base(prayer) + 2",
        ),
        "Nature Spirit ritual, Bloom, pouch and reward pipeline",
    )
    filliman = NATURE_FILLIMAN.read_text()
    require_text(
        filliman,
        (
            "%varp_druidspirit >= ^druidspirit_blessed_sickle",
            "%varp_druidspirit < ^druidspirit_added_pouch",
            "inv_total(inv, druid_pouch_empty) = 0",
            "inv_total(inv, druid_pouch) = 0",
            "if (inv_freespace(inv) = 0)",
            "inv_add(inv, druid_pouch_empty, 1);",
            "queue(druidspirit_quest_complete, 0, 0);",
            "stat_advance(crafting, 30000);", "stat_advance(hitpoints, 20000);",
            "stat_advance(defence, 20000);",
            "~quest_complete_rewards(quest_naturespirit",
        ),
        "Nature Spirit Filliman transformation and pouch recovery",
    )
    spawn = NATURE_GROTTO_SPAWN.read_text()
    require("druid_pouch_empty                             3443  9741 1 1" in spawn,
            "Nature Spirit: grotto must respawn the empty pouch")
    require("druid_pouch                                   3443  9741 1 1" not in spawn,
            "Nature Spirit: grotto restored an incorrectly charged pouch")
    require_text(
        NATURE_DECAY.read_text(),
        ("settimer(swamp_decay, 200);", "damage(uid, hitsplat_damage, 3);"),
        "Nature Spirit swamp decay",
    )


def check_priest_in_peril() -> None:
    """Priest in Peril as RSProx index 4459 (rev 241, 2026-11-02) recorded it:
    docs/rsprox-analysis/quests/priest_in_peril.md."""
    npc = _config(PIP_NPC)
    guardian_block = npc.split("[priestperilguarddog]", 1)[1].split(
        "[priestperilevilmonk1]", 1
    )[0]
    require_text(
        guardian_block,
        (
            "hitpoints=45", "attack=20", "strength=20", "defence=20",
            "magic=1", "ranged=1", "respawnrate=500",
            "param=attackrate,4", "param=damagetype,0", "param=death_drop,null",
            # 4459 [738..772]
            "param=attack_anim,dm_attack", "param=defend_anim,dm_block", "param=death_anim,dm_death",
            "param=attack_sound,wolf_attack", "param=defend_sound,wolf_hit", "param=death_sound,wolf_death",
        ),
        "Priest in Peril Temple Guardian config",
    )
    require("huntmode=aggressive" not in guardian_block,
            "Priest in Peril: Temple Guardian must remain non-aggressive")

    monk_contracts = {
        "priestperilevilmonk1": (
            "hitpoints=20", "attack=18", "strength=18", "defence=22",
            "magic=25", "ranged=1", "respawnrate=25",
            "param=attackrate,4", "param=damagetype,2", "param=death_drop,null",
        ),
        "priestperilevilmonk2": (
            "hitpoints=10", "attack=8", "strength=8", "defence=12",
            "magic=25", "ranged=1", "respawnrate=25",
            "param=attackrate,4", "param=damagetype,2",
            "param=strengthbonus,124", "param=death_drop,null",
        ),
        "priestperilevilmonk3": (
            "hitpoints=25", "attack=25", "strength=25", "defence=25",
            "magic=40", "ranged=1", "respawnrate=25",
            "param=attackrate,4", "param=damagetype,2", "param=death_drop,null",
        ),
    }
    for index, (monk, needles) in enumerate(monk_contracts.items()):
        block = npc.split(f"[{monk}]", 1)[1]
        later = list(monk_contracts)[index + 1:]
        if later:
            block = block.split(f"[{later[0]}]", 1)[0]
        # 4459 [1088..1134]: the punch, the unarmed block, the sounds; the
        # monks hunt by script from stage 4, never by huntmode.
        require_text(block, needles + (
            "param=defend_anim,human_unarmed_def", "param=attack_sound,unarmed_punch",
            "param=defend_sound,human_hit", "param=death_sound,human_death",
        ), f"Priest in Peril {monk} config")
        require("huntmode=aggressive" not in block,
                f"Priest in Peril: {monk} must not hunt by huntmode (4459: only once Roald is angry)")

    guardian = PIP_GUARDIAN.read_text()
    require_text(
        guardian,
        (
            "[proc,priestperil_dog_cellar_enter]", "~map_instance_from_square(0_53_154_0_0)",
            "npc_add(map_instance_coord($handle, 13, 44, 0), priestperilguarddog, 3000);",
            "[proc,priestperil_cellar_leave]()(boolean)", "p_telejump(0_53_54_13_50);",
            "[opnpc2,priestperilguarddog]", "[apnpc2,priestperilguarddog]",
            "@player_combat_start;", "@player_combat_start_ap;",
            "You have no reason to do that!", "[ai_queue3,priestperilguarddog]",
            "if (npc_findhero = ^false)", "npc_statheal(hitpoints, 0, 100);",
            "queue(priestperil_defeat_guardian, 0, 0);",
            "%varp_priestperil = ^priestperil_killed_dog;",
        ),
        "Priest in Peril instanced Guardian lifecycle",
    )
    require("obj_add" not in guardian,
            "Priest in Peril: Temple Guardian must not drop loot")
    require("priestperilguarddog" not in PIP_WORLD_SPAWN.read_text(),
            "Priest in Peril: the dump's Guardian remained in generated world spawns")
    require("priestperilguarddog                           3405  9902 0" in PIP_QUEST_SPAWN.read_text(),
            "Priest in Peril: the public Guardian (4459 [478]) is the quest's own spawn")
    require_text(
        PIP_TRAPDOORS.read_text(),
        ("loc_coord = 0_53_54_13_51 & %varp_priestperil = ^priestperil_agree_to_kill_dog",
         "~priestperil_dog_cellar_enter;"),
        "Priest in Peril trapdoor into the cellar copy",
    )
    require("~priestperil_cellar_leave = true" in PIP_LADDERS.read_text(),
            "Priest in Peril: the cellar ladder must leave the copy")

    magic = PLAYER_MAGIC.read_text()
    require_text(
        magic,
        (
            "[proc,npc_immune_to_magic]()(boolean)",
            "if (npc_type = priestperilguarddog)",
            "if (~npc_immune_to_magic = true)",
            "npc_stat(hitpoints) > 0 & ~npc_immune_to_magic = false",
        ),
        "Priest in Peril Guardian spell immunity",
    )
    require_text(
        POWERED_STAFF.read_text(),
        ("if (~npc_immune_to_magic = true)", "Your spells do not seem to affect it."),
        "Priest in Peril Guardian powered-staff immunity",
    )

    monks = PIP_MONKS.read_text()
    require_text(
        monks,
        (
            "[ai_opplayer2,priestperilevilmonk1]", "[ai_opplayer2,priestperilevilmonk2]",
            "[ai_opplayer2,priestperilevilmonk3]", "~npc_meleeattack;",
            # 4459 [1119] confuse, [1123] fire bolt, [1674] weaken
            "~npc_cast_spell(^confuse, npc_param(attackrate));",
            "~npc_cast_spell(^weaken, npc_param(attackrate));",
            "~npc_cast_spell_with_forced_max_hit(^fire_bolt, npc_param(attackrate), 8);",
            "if (npc_findhero = ^false)",
            "obj_add_private(npc_coord, bones, 1, ^lootdrop_duration, 100);",
            "def_int $robe = random(20);", "if ($robe = 0)",
            "obj_add_private(npc_coord, monkrobetop, 1, ^lootdrop_duration, 100);",
            "else if ($robe = 1)",
            "obj_add_private(npc_coord, monkrobebottom, 1, ^lootdrop_duration, 100);",
            "npc_type = priestperilevilmonk3 & %varp_priestperil < ^priestperil_unlocked_drezel",
            "obj_add_private(npc_coord, pipkey_gold, 1, ^lootdrop_duration, 100);",
            # 4459 [1136]
            'mes("<col=ef1020>Untradeable drop: Golden key</col>");',
            "%varbit_priestperilevilmonk_dead = 1;",
            "[softtimer,priestperil_monk_hunt]", "%varbit_priestperilevilmonk_hunt",
        ),
        "Priest in Peril monk AI, hunt and private loot",
    )
    require_text(
        PLAYER_HIT_FUNNEL.read_text(),
        (
            "npc_type = priestperilevilmonk1 | npc_type = priestperilevilmonk2 | npc_type = priestperilevilmonk3",
            "$xp_damage = divide($prepared, 4);",
        ),
        "Priest in Peril monk -75 percent XP",
    )

    monuments = PIP_MONUMENTS.read_text()
    require_text(
        monuments,
        (
            "[oploc1,priestperil_grave_base1]", "[oploc1,priestperil_grave_base7]",
            "[oploc2,priestperil_grave_base1]", "[oplocu,priestperil_grave_base7]",
            "enum(loc, int, monument_graves_locs, $loc)",
            "if ($grave_item = pipkey_iron)", "last_useitem ! pipkey_gold",
            "if (~obj_gettotal(pipkey_iron) > 0)",
            "inv_del(inv, pipkey_gold, 1);", "inv_add(inv, pipkey_iron, 1);",
            "setbit(%varp_torirs_priestperil_mausoleum, $swap_bit)",
            # 4459: 8 of 8 tries hit 1.
            "damage(uid, hitsplat_damage, 1);",
        ),
        "Priest in Peril fixed monuments and swaps",
    )
    require("varp_torirs_priestperil_mausoleum" in our_names("varp"),
            "Priest in Peril: durable monument varp missing from pack/<rev>/varp.names")

    gates = PIP_GATES.read_text()
    require_text(
        gates,
        (
            "[oploc1,pip_underground_door1]", "testbit(%varp_torirs_priestperil_mausoleum, 20)",
            "inv_total(inv, pipkey_gold) = 0", "setbit(%varp_torirs_priestperil_mausoleum, 20)",
            "[oploc1,pip_underground_door2]", "%varp_priestperil < ^priestperil_meet_in_mausoleum",
            "The gate is securely locked.", "loc_add($gate, inviswall, $rot, wall_straight, 2);",
        ),
        "Priest in Peril durable gate unlock",
    )

    require_text(
        PIP_KING.read_text(),
        (
            "[label,roald_priestperil_dialogue]", "%varp_priestperil = ^priestperil_started;",
            "%varp_priestperil = ^priestperil_return_to_drezel;",
            "%varbit_priestperil_returned_to_roald = 1;",
            "%varbit_priestperilevilmonk_hunt = 1;",
        ),
        "Priest in Peril King Roald start and return path",
    )
    require_text(
        PIP_TEMPLE_DOORS.read_text(),
        ("[proc,priestperil_door_drezel]", "%varp_priestperil = ^priestperil_agree_to_kill_dog;",
         "%varbit_priestperil_returned_to_fake_drezel = 1;"),
        "Priest in Peril temple deception",
    )
    require_text(
        PIP_TRAPPED_DREZEL.read_text(),
        (
            "[oplocu,pip_prisondoor]", "inv_del(inv, pipkey_iron, 1);",
            "%varp_priestperil = ^priestperil_unlocked_drezel;",
            "%varp_priestperil = ^priestperil_find_drezel_key;",
            "inv_del(inv, bucket_murkywater, 1);", "inv_add(inv, bucket_blessedwater, 1);",
        ),
        "Priest in Peril cell and blessing",
    )
    require_text(
        PIP_COFFIN.read_text(),
        (
            "last_useitem = bucket_blessedwater", "%varp_priestperil = ^priestperil_poured_blessed_water;",
            "inv_del(inv, bucket_blessedwater, 1);", "inv_add(inv, bucket_empty, 1);",
            'Pour the blessed water over the coffin?',
        ),
        "Priest in Peril vampyre containment",
    )

    well = PIP_WELL.read_text()
    require_text(
        well,
        (
            "[oploc1,priestperil_well]", "[proc,priestperil_use_well]",
            "inv_del(inv, bucket_empty, 1);", "inv_add(inv, bucket_murkywater, 1);",
            "inv_add(inv, bucket_water, 1);", "[oploc1,pip_underground_wall_side_withportal]",
            "%varp_priestperil = ^priestperil_access_holy_barrier", "p_telejump(0_53_54_31_29);",
            "[label,priestperil_barrier_blocked]", "[oploc1,pipeastsidetrapdoor]",
            "[oploc1,pipeastsidetrapdoor_open]", "p_telejump(0_53_154_48_31);",
        ),
        "Priest in Peril well and holy barrier",
    )
    myreque_well = PIP_MYREQUE_WELL.read_text()
    require(myreque_well.count("[oplocu,priestperil_well]") == 1,
            "Priest in Peril: shared well must have one item-use trigger")
    require_text(
        myreque_well,
        ("if (last_useitem = bucket_empty)", "~priestperil_use_well;", "last_useitem != burgh_rod_command2"),
        "Priest in Peril/In Aid of the Myreque shared well dispatch",
    )

    drezel = PIP_DREZEL.read_text()
    require_text(
        drezel,
        (
            "[opnpc1,priestperiltrappedmonk2]", "[opnpcu,priestperiltrappedmonk2]",
            "add(inv_total(inv, blankrune), inv_total(inv, blankrune_high))",
            # 4459 [1791]: one stage write per essence.
            "%varp_priestperil = add(%varp_priestperil, 1);",
            "stat_advance(prayer, ^priestperil_reward_prayer_xp);",
            "inv_add(inv, dagger_wolfbane, 1);", "~quest_complete_rewards_at(quest_priestinperil",
            "if (~obj_gettotal(dagger_wolfbane) = 0)", "%varp_priestperil = ^priestperil_access_holy_barrier;",
            "%varbit_priestperil_ending_dialogue = 1;",
        ),
        "Priest in Peril essence, reward, reclaim and barrier access",
    )


def check_regicide() -> None:
    route = REG_ROUTE.read_text()
    require_text(
        route,
        (
            "[oploc1,regicide_voyage_temple_well1]", "p_teleport(0_36_150_39_22);",
            "[zone,0_36_50_8_16]", "@regicide_idris_encounter;",
            "npc_add(map_findsquare(coord, 1, 3, ^map_findsquare_lineofwalk), regicide_good_elf1, 200);",
            "npc_setowner;", "[oploc1,regicide_cross_over2_tyras_camp]",
            "stat(agility) < 56", "regicide_old_camp_guard, 500", "regicide_cross_over3", "^regicide_entered_camp",
            "[zone,0_40_51_24_32]", "@regicide_arianwyn_encounter;",
            "%varp_regicide_quest = ^regicide_spoken_arianwyn;", "[opheld1,regicide_iorwerth_message]",
        ),
        "Regicide Well, Idris, private guard and Arianwyn route",
    )

    traps = REG_TRAPS.read_text()
    require_text(
        traps,
        (
            "[oploc1,regicide_trap_woodspring]", "damage(uid, hitsplat_damage, 8);",
            "[oploc1,regicide_trap_tripwire]", "queue(poison_player, 0, 10);",
            "[oploc1,regicide_pitfall_corner]", "damage(uid, hitsplat_damage, 15);",
            "[oploc1,regicide_logbalance1_start]", "stat(agility) < 45",
            "[timer,regicide_tripwire_walk]", "[timer,regicide_pitfall_walk]",
        ),
        "Regicide forest hazards",
    )

    guard = REG_GUARD.read_text()
    drops = REG_DROP.read_text()
    require_text(
        guard,
        (
            "[ai_queue3,regicide_tyras_guard]\n@wiki_tyras_guard_drop;",
            "[ai_queue3,regicide_tyras_camp_guard]", "queue(regicide_quest_guard_defeated, 0, 0);",
            "@wiki_tyras_guard_drop;",
            "[queue,regicide_quest_guard_defeated]", "%varp_regicide_quest = ^regicide_defeated_guard;",
        ),
        "Regicide encounter-specific guard credit",
    )
    require("regicide_tyras_guard_defeated" not in guard,
            "Regicide: generic guard death can still satisfy quest stage")
    require_text(
        drops,
        (
            "[ai_queue3,regicide_old_camp_guard]", "queue(regicide_quest_guard_defeated, 0, 0);",
            "def_int $dropint = random(128);", "obj_add(npc_coord, ~randomjewel, ^lootdrop_duration);",
        ),
        "Regicide exact Tyras guard loot",
    )

    bomb = REG_BOMB.read_text()
    still = REG_STILL.read_text()
    require_text(
        bomb,
        (
            "inv_getobj(worn, ^wearpos_hands) = null", "damage(uid, hitsplat_damage, 8);",
            "stat(crafting) < 10", "inv_total(inv, ball_of_wool) < 4",
            "inv_total(inv, tinderbox) = 0", "anim(regicide_catapultwind, 0);",
            "loc_anim(fire_catapult);", "regicide_barrelflight", "regicide_tent_human_fire",
            "%varp_regicide_quest = ^regicide_killed_tyras;",
        ),
        "Regicide bomb and catapult pipeline",
    )
    require_text(
        still,
        (
            "[oplocu,regicide_fractionalizing_still]", "[if_close,regicide_still]",
            "[if_button,regicide_still:regicide_add_coal]", "[softtimer,regicide_still_progress]",
            "%varp_regicide_still_total >= 26", "inv_add(inv, regicide_barrel_naphtha, 1);",
        ),
        "Regicide fractionalising still",
    )
    shared_still = REG_SHARED_STILL.read_text()
    require("if (inv_total(inv, regicide_barrel_tar) >= 1)" not in shared_still,
            "Regicide: shared MEP handler restored the ten-coal still shortcut")
    grind = (CONTENT / "osrs243/skill_herblore/scripts/grind_ingredient.rs2").read_text()
    require_text(
        grind,
        (
            "if ($grindable = regicide_quicklime)", "inv_total(inv, pot_empty) = 0",
            "min(5, sub(stat(hitpoints), 1))", "inv_add(inv, regicide_quicklime_dust, 1);",
        ),
        "Regicide quicklime grinding",
    )
    xp = PLAYER_HIT_FUNNEL.read_text()
    require_text(
        xp,
        ("npc_type = regicide_old_camp_guard", "npc_type = regicide_tyras_camp_guard",
         "npc_type = regicide_tyras_guard", "$xp_damage = scale(105, 100, $prepared);"),
        "Regicide Tyras guard XP modifier",
    )
    king = REG_KING.read_text()
    require_text(
        king,
        (
            "case ^regicide_killed_tyras, ^regicide_reported_iorwerth :", "case ^regicide_spoken_arianwyn :",
            "stat_advance(agility, 137500);", "inv_add(inv, coins, 15000);",
            "~quest_complete_rewards(quest_regicide", "%varp_regicide_quest = ^regicide_complete;",
        ),
        "Regicide Arianwyn gate and reward",
    )


def check_tai_bwo_wannai_trio() -> None:
    monkey = TBWT_MONKEY.read_text()
    require_text(
        monkey,
        (
            "[opnpc2,monkey]", "~player_attackrange(inv_getobj(worn, ^wearpos_rhand))",
            "%varp_tbwt_main >= ^tbwt_started & %varp_tbwt_main < ^tbwt_complete & $attackrange <= 1",
            "npc_setmode(playerescape);", "@player_combat_start;", "[ai_queue3,monkey]",
            "obj_add(npc_coord, tbwt_monkey_corpse, 1, ^lootdrop_duration);",
            "obj_add(npc_coord, mm_normal_monkey_bones, 1, ^lootdrop_duration);",
        ),
        "Tai Bwo Wannai Trio monkey",
    )

    core = TBWT_CORE.read_text()
    require_text(
        core,
        (
            "[proc,tbwt_is_kp_spear]", "brut_rune_spear_kp",
            "[proc,tbwt_is_acceptable_tamayu_spear]", "iron_spear, iron_spear_p",
            "dragon_spear, dragon_spear_p", "brut_iron_spear, brut_iron_spear_p",
            "[proc,tbwt_kp_weapon_for]", "case black_spear : return(tbwt_black_spear_kp);",
            "case brut_rune_spear : return(brut_rune_spear_kp);",
            "[opheldu,tbwt_poisonous_karambwan_paste]", "inv_setslot(inv, last_useslot, $product, 1);",
            "[oploc1,tbwt_bamboo_door]", "~door_selfstage_open;",
            "[oploc2,tbwt_bamboo_door]", "~door_selfstage_close;",
            "%varp_torirs_tbwt_tinsay < ^tbwt_tinsay_claimed_final_reward | %varp_tbwt_tiadeche < ^tbwt_tiadeche_claimed_final_reward",
            "@pray_at_altar(stat_base(prayer));", "[queue,tbwt_quest_complete]",
            # The real scroll (wiki File:Tai_Bwo_Wannai_Trio_reward_scroll.png) lists
            # the brothers' four XP rewards and no coins line; seam b49-seam2.
            '"5000 Fishing XP|5000 Cooking XP|2500 Attack XP|2500 Strength XP", tbwt_raw_karambwan);',
        ),
        "Tai Bwo Wannai Trio core item, door, altar and reward contract",
    )
    require("black_spear, black_spear_p" not in core,
            "Tai Bwo Wannai Trio: black spear restored to Tamayu acceptance list")

    tamayu = TBWT_TAMAYU.read_text()
    require_text(
        tamayu,
        (
            "sub(4, $current)", "~set_tbwt_tamayu_agility_count(add($doses, $current));",
            "~tbwt_is_acceptable_tamayu_spear($spear)", "~tbwt_is_kp_spear($spear)",
            "testbit(%varp_torirs_tbwt_flags, ^tbwt_tamayu_received_acceptable_spear) = ^true",
            "testbit(%varp_torirs_tbwt_flags, ^tbwt_tamayu_received_kp_spear) = ^true",
            "npc_add(^tbwt_tamayu_hunter_cutscene_spawn, tbwt_tamayu_hunter, 200);",
            "npc_add(^tbwt_shaikahan_cutscene_spawn, tbwt_beast_cutscene, 200);",
            "npc_add(^tbwt_tamayu_hunter_cutscene_final_spawn, tbwt_tamayu_final_hunter, 100);",
            "npc_add(^tbwt_shaikahan_cutscene_final_spawn, tbwt_beast_cutscene, 100);",
            "sound_synth(beast_hit, 1, 0);", "%varp_torirs_tbwt_tamayu = ^tbwt_tamayu_complete;",
        ),
        "Tai Bwo Wannai Trio Tamayu hunt",
    )
    require(tamayu.count("npc_setowner;") >= 4,
            "Tai Bwo Wannai Trio: every hunt actor must be owner-private")

    jogre = TBWT_JOGRE.read_text()
    require_text(
        jogre,
        (
            "[label,tbwt_smelt_jogre_bones]", "stat_advance(cooking, 250);",
            "[label,tbwt_jogre_bones_superheat]", "~delete_spell_runes(~get_spell_data(^superheat_item));",
            "~give_spell_xp(~get_spell_data(^superheat_item));",
            "[label,light_jogre_bones_inv](int $slot)", "stat(firemaking) < 30",
            "walktrigger(clear_jogre_timer);", "stat_advance(firemaking, 900);",
            "loc_add($fire_coord, bones_in_paste_fire", "obj_addall($fire_coord, tbwt_burnt_jogre_bones, 1, 100);",
            "[label,cook_pasty_jogre_bones](obj $bones)", "tbwt_burnt_jogre_bones_marinated_in_karambwanji",
            "[label,explode_cooked_jogre_bones](obj $bones)", "inv_add(inv, ashes, 1);",
            "damage(uid, hitsplat_damage, 2);",
        ),
        "Tai Bwo Wannai Trio jogre-bone pipeline",
    )
    require_text(TBWT_FIREMAKING.read_text(),
                 ("last_useitem = tbwt_jogre_bones", "@light_jogre_bones_inv(last_useslot);"),
                 "Tai Bwo Wannai Trio Firemaking hook")
    require_text(TBWT_SUPERHEAT.read_text(),
                 ("if ($ore1 = tbwt_jogre_bones)", "@tbwt_jogre_bones_superheat;"),
                 "Tai Bwo Wannai Trio Superheat hook")

    grind = _config(TBWT_GRIND)
    for source, product in (
        ("tbwt_raw_karambwan", "tbwt_raw_karambwan_paste"),
        ("tbwt_poorly_cooked_karambwan", "tbwt_poisonous_karambwan_paste"),
        ("tbwt_cooked_karambwan", "tbwt_cooked_karambwan_paste"),
        ("tbwt_raw_karambwanji", "tbwt_raw_karambwanji_paste"),
        ("tbwt_cooked_karambwanji", "tbwt_cooked_karambwanji_paste"),
    ):
        require_text(grind, (f"data=input,{source}", f"data=output,{product}"),
                     f"Tai Bwo Wannai Trio grind row {source}")

    cooking = TBWT_COOKING.read_text()
    require_text(
        cooking,
        (
            "[label,cook_tbwt_karambwan](category $source, boolean $thorough, int $count)",
            "%varp_torirs_tbwt_tinsay >= ^tbwt_tinsay_claimed_final_reward & stat(cooking) >= 30",
            '"Cook it thoroughly."', "stat_random(cooking, 70, 256)",
            "inv_add(inv, tbwt_burnt_karambwan, 1);", "inv_add(inv, tbwt_cooked_karambwan, 1);",
            "stat_advance(cooking, 1900);", "inv_add(inv, tbwt_poorly_cooked_karambwan, 1);",
            "stat_advance(cooking, 800);", "@cook_pasty_jogre_bones(last_useitem);",
            "@explode_cooked_jogre_bones(last_useitem);",
        ),
        "Tai Bwo Wannai Trio Karambwan cooking",
    )
    require_text(
        _config(TBWT_COOKING_ROWS),
        ("data=uncooked,tbwt_raw_karambwanji", "data=cooked,tbwt_cooked_karambwanji",
         "data=experience,100", "data=uncooked,tbwt_raw_karambwan", "data=burnt,tbwt_burnt_karambwan"),
        "Tai Bwo Wannai Trio cooking discovery rows",
    )
    poison = TBWT_POISON.read_text()
    require_text(poison,
                 ("case tbwt_dragon_spear_kp : return(dragon_spear);",
                  "case brut_bronze_spear_kp : return(brut_bronze_spear);",
                  "case brut_rune_spear_kp : return(brut_rune_spear);"),
                 "Tai Bwo Wannai Trio cleaning cloth reverse map")

    tamayu_final = TBWT_TAMAYU_FINAL.read_text()
    tiadeche_final = TBWT_TIADECHE_FINAL.read_text()
    tinsay_final = TBWT_TINSAY_FINAL.read_text()
    require_text(tamayu_final,
                 ("inv_freespace(inv) < 1", "stat_advance(attack, 25000);",
                  "stat_advance(strength, 25000);", "inv_add(inv, tbwt_rune_spear_kp, 1);",
                  "else @tamayus_spear_stall__1_open;"),
                 "Tai Bwo Wannai Trio Tamayu reward and shop gate")
    require_text(tiadeche_final,
                 ("stat_advance(fishing, 50000);", "else @tiadeches_karambwan_stall_open;"),
                 "Tai Bwo Wannai Trio Tiadeche reward and shop gate")
    require("properly cook Karambwan" not in tiadeche_final,
            "Tai Bwo Wannai Trio: Tiadeche incorrectly teaches modern Karambwan cooking")
    require_text(tinsay_final,
                 ("stat_advance(cooking, 50000);", "teaches you how to cook Karambwan thoroughly"),
                 "Tai Bwo Wannai Trio Tinsay cooking lesson")

    tamayu_shop = TBWT_TAMAYU_SHOP.read_text()
    tiadeche_shop = TBWT_TIADECHE_SHOP.read_text()
    require("[opnpc3," not in tamayu_shop and "[opnpc3," not in tiadeche_shop,
            "Tai Bwo Wannai Trio: generated shops must not bind pre-quest/cutscene owners")
    require_text(SHOP_GENERATOR.read_text(),
                 ('"tamayus_spear_stall__1": []', '"tiadeches_karambwan_stall": []',
                  "QUEST_GATED_OWNER_OVERRIDES.get(shop_key, override.get(\"owners\", discovered_owners))"),
                 "Tai Bwo Wannai Trio durable shop generation gate")
    require_text(_config(TBWT_TAMAYU_STOCK),
                 ("stock1=tbwt_bronze_spear_kp,10,10", "stock6=tbwt_rune_spear_kp,0,100",
                  "stock7=tbwt_cleaning_cloth,10,5"),
                 "Tai Bwo Wannai Trio Tamayu stock")
    require_text(_config(TBWT_TIADECHE_STOCK),
                 ("stock1=tbwt_raw_karambwan,10,10", "stock2=tbwt_raw_karambwanji,50,10",
                  "stock3=tbwt_karambwan_vessel,2,100"),
                 "Tai Bwo Wannai Trio Tiadeche stock")
    require_text(_config(TBWT_NPC),
                 ("[tbwt_tamayu_multinpc_house]", "multinpc7=tbwt_tamayu_final"),
                 "Tai Bwo Wannai Trio returned Tamayu form")

    shaikahan = TBWT_SHAIKAHAN.read_text()
    require_text(shaikahan,
                 ("[opnpc2,tbwt_beast]", "%varp_tbwt_main < ^tbwt_complete", "@player_combat_start;"),
                 "Tai Bwo Wannai Trio post-quest Shaikahan gate")
    require_text(PLAYER_HIT_FUNNEL.read_text(),
                 ("npc_type = tbwt_beast & ~tbwt_is_kp_spear", "$prepared = 0;"),
                 "Tai Bwo Wannai Trio Shaikahan direct-damage immunity")
    require_text(_config(TBWT_COMBAT_NPC),
                 ("[tbwt_beast]", "hitpoints=100", "attack=80", "strength=80", "defence=25",
                  "param=attackrate,4", "param=damagetype,1", "param=death_drop,tbwt_beast_bones"),
                 "Tai Bwo Wannai Trio Shaikahan combat row")


def check_troll_stronghold() -> None:
    core = TROLL_CORE.read_text()
    require_text(
        core,
        (
            "[oploc1,troll_climbingrocks]", "%varp_troll_quest < ^troll_started",
            "stat(agility) < 15", "inv_total(worn, death_climbingboots) = 0",
            "[mapzone,0_45_56]", "[proc,troll_ensure_dad]", "npc_setowner;",
            "[oploc1,troll_stronghold_arena_exit_left]", "%varbit_troll_accepted_challenge = ^true",
            "[oploc1,troll_stronghold_prison_door_closed]", "inv_del(inv, troll_key_prison, 1);",
            "[mapzone,0_44_157]", "[proc,troll_ensure_prisoners]",
            "npc_add(0_44_157_11_29, troll_godric, 32000);",
            "npc_add(0_44_157_11_33, troll_eadgar, 32000);",
            "[label,troll_unlock_cell_1]", "%varp_troll_quest = ^troll_freed_godric;",
            "inv_del(inv, troll_key_godric, 1);", "[label,troll_unlock_cell_2]",
            "%varbit_troll_freed_eadgar = ^true;", "inv_del(inv, troll_key_eadgar, 1);",
            "[proc,troll_npc_forcewalk]",
            # RSProx index 4455 [2261]: the completion on the click of Dunstan's last
            # page (a label he jumps to), not a queue; his branch checks the space.
            "[label,troll_quest_complete]", "%varp_troll_quest = ^troll_complete;",
            "inv_add(inv, law_talisman, 1);", "~quest_complete_rewards(quest_trollstronghold",
        ),
        "Troll Stronghold route, private prisoners and reward",
    )
    require(core.count("npc_setowner;") >= 3,
            "Troll Stronghold: Dad and both prisoners must be owner-private")

    # RSProx index 4455 [717..980] (docs/rsprox-analysis/quests/troll_stronghold_dad.md):
    # Attack is the challenge (varbit + page on the op tick), Attack is refused
    # after the surrender whatever was answered, the plain swing and the
    # treetrunk throw (5 tiles from the player, the hit two ticks later), the
    # surrender on the hit that leaves him under 20 (the splat still lands).
    dad = TROLL_DAD.read_text()
    require_text(
        dad,
        (
            "[opnpc2,troll_champion]", "[apnpc2,troll_champion]",
            "[proc,troll_champion_attack_gate]", "You don't need to fight him again.",
            "[proc,troll_champion_challenge]", "Tiny human brave. Dad squish!",
            "npc_attackplayer;",
            "[ai_opplayer2,troll_champion]", "random(3) = 0",
            "npc_anim(troll_attack, 0);", "sound_synth(troll_champion_attack, 1, 0);",
            "[label,troll_dad_treetrunk]", "npc_anim(troll_treetrunk_attack, 0);",
            "sound_synth(troll_champion_swing, 1, 0);", "anim(human_troll_flyback, 20);",
            "p_exactmove(coord, $dest, 20, 40, $exact);", "[proc,troll_dad_throw_dest]",
            "[ai_queue2,troll_champion]", "npc_stat(hitpoints) < 20",
            "[label,troll_dad_surrender]", "%varp_troll_quest = ^troll_defeated_dad;",
            "Stop! You win. Not hurt Dad.",
            "I'm not done yet! Prepare to die!", "%varbit_troll_to_the_death = ^true;",
            "[ai_queue3,troll_champion]", "obj_add(npc_coord, big_bones, 1",
            "random(400) = 0", "random(10025) < 2", "troll_spectator7",
        ),
        "Troll Stronghold Dad combat contract",
    )

    guards = TROLL_GUARDS.read_text()
    require_text(
        guards,
        (
            "[ai_timer,troll_prison_guard1]", "[ai_timer,troll_prison_guard2]",
            "npc_changetype_keepall(troll_prison_guard1_awake, 500)",
            "npc_changetype_keepall(troll_prison_guard2_awake, 500)",
            "[opnpc3,troll_prison_guard1]", "troll_key_godric",
            "[opnpc3,troll_prison_guard2]", "troll_key_eadgar",
            "stat(thieving) < 30", "stat_random(thieving, 60, 300) = false",
            "npc_setmode(opplayer2);", "inv_total(inv, $key) > 0",
            "inv_freespace(inv) = 0", "sound_synth(pick, 1, 0);",
        ),
        "Troll Stronghold Twig/Berry wake and pickpocket contract",
    )

    general_drop = TROLL_GENERAL_DROP.read_text()
    require_text(
        general_drop,
        (
            "[ai_queue3,troll_general]", "[ai_queue3,troll_general2]",
            "[ai_queue3,troll_general3]", "~obj_gettotal(troll_key_prison) = 0",
            "obj_add_private(npc_coord, troll_key_prison, 1", "random(128)",
            "~troll_gem_drop(true)", "random(28) = 0", "random(98) = 0",
            "random(400) = 0", "random(10025) < 2",
        ),
        "Troll Stronghold general key and drop contract",
    )
    guard_drop = TROLL_GUARD_DROP.read_text()
    require_text(
        guard_drop,
        (
            "[ai_queue3,troll_prison_guard1]", "[ai_queue3,troll_prison_guard2]",
            "obj_add_private(npc_coord, troll_key_godric, 1",
            "obj_add_private(npc_coord, troll_key_eadgar, 1", "random(128)",
            "~troll_uncommon_seed", "[proc,troll_uncommon_seed]", "random(1048)",
            "~troll_gem_drop(false)", "[proc,troll_gem_drop]", "random(45) = 0",
            "random(268) = 0", "random(400) = 0", "random(10025) < 2",
        ),
        "Troll Stronghold Twig/Berry key and drop contract",
    )

    overlay = _config(TROLL_NPC)
    require_text(
        overlay,
        (
            "[troll_champion]", "timer=1", "param=elemental_weakness_percent,40",
            "param=combat_xp_multiplier,1050", "param=death_drop,null",
            "[troll_general]", "[troll_general2]", "[troll_general3]",
            "param=elemental_weakness_percent,20", "param=combat_xp_multiplier,1075",
            "[troll_prison_guard1]", "[troll_prison_guard1_awake]",
            "[troll_prison_guard2]", "[troll_prison_guard2_awake]",
        ),
        "Troll Stronghold NPC overlays",
    )
    require_text(
        _config(TBWT_COMBAT_NPC),
        (
            "[troll_champion]", "hitpoints=120", "attack=60", "strength=120", "defence=50",
            "param=attackrate,8", "[troll_general]", "hitpoints=140",
            "attack=70", "strength=140", "defence=40", "param=attackrate,4",
            "[troll_prison_guard1]", "hitpoints=90", "attack=40",
            "strength=90", "defence=25", "param=attackrate,6",
        ),
        "Troll Stronghold generated combat rows",
    )
    # x1.0 for every npc that is not boosted is a statement on each npc now
    # (server_fields.generated.npc), not the param's default, which is absent.
    require_text(_config(COMBAT_PARAM),
                 ("[combat_xp_multiplier]", "default=0"),
                 "Troll Stronghold combat-XP parameter")
    require_text(_config(
                     CONTENT / "osrs243/_explicit/configs/server_fields.generated.npc"),
                 ("param=combat_xp_multiplier,1000",),
                 "every unboosted npc states combat_xp_multiplier=1000")
    require_text(COMBAT_XP.read_text(),
                 ("scale(npc_param(combat_xp_multiplier), 1000, multiply($damage, 10))",),
                 "Troll Stronghold combat-XP multiplier application")

    require("troll_champion" not in TROLL_DAD_SPAWN.read_text(),
            "Troll Stronghold: Dad must not have a public static spawn")
    prison_spawns = TROLL_PRISON_SPAWN.read_text()
    require("troll_godric" not in prison_spawns and "troll_eadgar" not in prison_spawns,
            "Troll Stronghold: prisoners must not have public static spawns")

    require_text(
        TROLL_DENULTH.read_text(),
        ("%varp_troll_quest >= ^troll_started", "[label,denulth_troll]",
         "%varp_troll_quest = ^troll_started;", "[label,denulth_trollquest]"),
        "Troll Stronghold Denulth start and reminders",
    )
    require_text(
        TROLL_DUNSTAN.read_text(),
        ("%varp_troll_quest = ^troll_freed_godric", "inv_freespace(inv) = 0",
         "@troll_quest_complete;", "~obj_gettotal(law_talisman) = 0",
         "[label,dunstan_lawtali]", "inv_total(inv, coins) < 1000",
         "inv_del(inv, coins, 1000);", "inv_add(inv, law_talisman, 1);"),
        "Troll Stronghold Dunstan completion and replacement",
    )


def check_shades_of_mortton() -> None:
    core = MORTTON_CORE.read_text()
    require_text(
        core,
        (
            "[proc,mortton_mix_serum]", "~attempt_brew_potion($ashes_slot, $tarromin_slot)",
            "%varp_morttonquest = ^mortton_made_serum;", "[proc,mortton_quest_complete]",
            "%varp_morttonquest = ^mortton_quest_complete;", "stat_advance(crafting,20000);",
            "stat_advance(herblore,20000);", "shadekey_silver_purple",
        ),
        "Shades of Mort'ton quest and reward route",
    )

    shades = MORTTON_SHADES.read_text()
    require_text(
        shades,
        (
            "[ai_queue3,_shade]", "npc_param(death_drop)",
            "npc_type = shadeshadow_level1 | npc_type = shade_level1",
            "queue(mortton_quest_shade_kill, 0, 0);", "[queue,mortton_quest_shade_kill]",
            "%varp_morttonquest = ^mortton_killed_5_shades;", "random(20) = 0",
            "stat_sub(strength, 1, 0);", "%varp_torirs_temple_sanctity = min(3000",
        ),
        "Shades of Mort'ton shade combat, remains and five-kill credit",
    )

    temple = MORTTON_TEMPLE.read_text()
    require_text(
        temple,
        (
            "[oploc1,_temple_wall]", "stat(crafting) < 20",
            "inv_total(inv, hammer) < 1 & inv_total(inv, flamtaer_hammer) < 1",
            "[proc,mortton_temple_crafting_roll]", "$crafting_bonus = 40",
            "~mortton_has_temple_timber", "inv_del(inv, swamppaste, 5);",
            "[timer,sanctity_drain]", "[timer,mortton_temple_attack]",
            "%current_temple_build = max(0, sub(%current_temple_build, 20));",
            "[proc,mortton_degrade_temple_wall]", "[oploc1,templefire_altar_nofire]",
            "%varp_morttonquest = ^mortton_created_sacred_oil;",
        ),
        "Shades of Mort'ton Flamtaer temple contract",
    )

    pyre = MORTTON_PYRE.read_text()
    require_text(
        pyre,
        (
            "[label,create_sacred_logs]", "pyre_required_doses",
            "[proc,mortton_pyromancer_xp]", "if ($bonus = 20) $bonus = 25;",
            "[oploc1,temple_pyre]", "[proc,mortton_best_pyre_logs]",
            "[oploc1,_pyre_loaded]", "[proc,mortton_best_pyre_remains]",
            "[oploc1,_pyre_remains_loaded]", "[label,light_funeral_pyre]",
            "%varbit_morytania_diary_elite_complete", "%varbit_morytania_diary_hard_complete",
            "[proc,mortton_pyre_prayer_xp]", "[proc,give_shade_rewards]",
            "obj_add_private($coord, $reward, $count, 500, 500);",
        ),
        "Shades of Mort'ton pyre, XP and private reward contract",
    )
    pyre_config = _config(MORTTON_PYRE_CONFIG)
    for section, level, fire_xp, doses in (
        ("pyre_logs", 5, 505, 2), ("pyre_oak_logs", 20, 700, 2),
        ("pyre_willow_logs", 35, 1000, 3), ("pyre_teak_logs", 40, 1200, 3),
        ("pyre_arctic_logs", 47, 1585, 2), ("pyre_maple_logs", 50, 1750, 3),
        ("pyre_mahogany_logs", 55, 2100, 3), ("pyre_yew_logs", 65, 2550, 4),
        ("pyre_camphor_logs", 71, 3200, 4), ("pyre_magic_logs", 80, 4045, 4),
        ("pyre_ironwood_logs", 85, 4350, 4), ("pyre_redwood_logs", 95, 5000, 4),
        ("pyre_rosewood_logs", 97, 5900, 4),
    ):
        require_text(pyre_config,
                     (f"[{section}]", f"param=pyre_level,{level}",
                      f"param=pyre_fm_experience,{fire_xp}",
                      f"param=pyre_required_doses,{doses}"),
                     f"Shades of Mort'ton {section} pyre row")

    shade_config = _config(MORTTON_SHADE_CONFIG)
    for section, low, high, low_key, high_key in (
        ("loar_shades", 200, 300, 0, 790),
        ("phrin_shades", 400, 500, 125, 665),
        ("riyl_shades", 600, 700, 125, 665),
        ("asyn_shades", 800, 900, 282, 508),
        ("fiyr_shades", 2000, 4000, 634, 156),
        ("urium_shades", 2000, 7000, 790, 0),
    ):
        require_text(shade_config,
                     (f"[{section}]", f"param=shades_low_coin,{low}",
                      f"param=shades_high_coin,{high}",
                      f"param=shades_low_key_chance,{low_key}",
                      f"param=shades_high_key_chance,{high_key}"),
                     f"Shades of Mort'ton {section} reward row")

    catacombs = MORTTON_CATACOMBS.read_text()
    require_text(
        catacombs,
        (
            "[label,enter_shade_catacombs]", "%varp_morttonquest < ^mortton_quest_complete",
            "[oploc1,shadelair_steeldoor]", "[oploc1,shadelair_blackdoor]",
            "[oploc1,shadelair_silverdoor]", "[oploc1,shadelair_golddoor]",
            "[label,open_shade_chest]", "add(inv_freespace(inv), 1) < $slots_needed",
            "inv_del(inv, $key, 1);", "~mortton_chest_preroll(shades_lock_bronze, 0)",
            "~mortton_chest_preroll(shades_lock_steel, 599)",
            "~mortton_chest_preroll(shades_lock_black, 186)",
            "~mortton_chest_preroll(shades_lock_silver, 76)",
            "~mortton_chest_preroll(shades_lock_gold, 54)",
            "sub(63, $wealth_bonus)", "[proc,mortton_splitbark_reward]",
            "~obj_gettotal(flamtaer_bag) = 0 & random(2) = 0",
            "[oplocu,shade_lair_temple_altar]", "%varp_torirs_mortton_altar_charges = add",
            "[oploc1,shade_lair_temple_altar]", "stat_heal(prayer, stat_base(prayer), 0);",
        ),
        "Shades of Mort'ton catacombs, chest and Altar of the Damned contract",
    )
    require(catacombs.count("@open_shade_chest(") == 50,
            "Shades of Mort'ton: all 25 chests need open and item-use handlers")

    coffin = MORTTON_COFFIN.read_text()
    require_text(
        coffin,
        (
            "[opnpc1,shades_coffin_keeper]", "[proc,mortton_dampe_repair]",
            "[proc,mortton_coffin_fill]", "~mortton_coffin_fill(3)",
            "~mortton_coffin_fill(8)", "~mortton_coffin_fill(14)",
            "~mortton_coffin_fill(20)", "~mortton_coffin_fill(28)",
            "[proc,mortton_coffin_empty]", "shade_bones6", "shade_bones1",
            "[proc,mortton_coffin_remove_lock]", "[proc,mortton_coffin_destroy]",
            "inv_clear(mortton_coffin_storage);",
        ),
        "Shades of Mort'ton Dampe and wearable coffin contract",
    )
    require_text(_config(MORTTON_COFFIN_CONFIG),
                 ("[mortton_coffin_storage]", "size=28"),
                 "Shades of Mort'ton private coffin storage")

    require_text(MORTTON_AFFLICTED.read_text(),
                 ("[proc,207_cure_affliction_reward]", "[proc,208_cure_affliction_reward]",
                  "inv_add(inv, shadekey_bronze_bloodred, 1);"),
                 "Shades of Mort'ton afflicted serum reward tables")
    require_text(MORTTON_RAZMIRE.read_text(),
                 ("%varp_morttonquest = ^mortton_kill_shades;", "[label,razmire_general_open]",
                  "[label,razmire_building_open]"),
                 "Shades of Mort'ton Razmire route and shops")
    require_text(MORTTON_ULSQUIRE.read_text(),
                 ("%varp_morttonquest = ^mortton_shades_to_ulsquire;",
                  "~mortton_quest_complete;", "inv_add(inv, oliveoil3, 1);"),
                 "Shades of Mort'ton Ulsquire route")


def check_fremennik_trials() -> None:
    npc = _config(VIKING_NPC)
    for form, hp, attack, strength, defence, speed in (
        ("viking_enemy1", 30, 20, 20, 20, 4),
        ("viking_enemy2", 50, 40, 40, 40, 4),
        ("viking_enemy3", 70, 60, 60, 60, 4),
        ("viking_enemy4", 255, 255, 5, 255, 1),
    ):
        start = npc.index(f"[{form}]")
        end = npc.find("\n[", start + 1)
        block = npc[start:] if end == -1 else npc[start:end]
        require_text(
            block,
            (f"hitpoints={hp}", f"attack={attack}", f"strength={strength}",
             f"defence={defence}", f"param=attackrate,{speed}",
             "param=death_drop,null"),
            f"The Fremennik Trials {form} combat row",
        )
    start = npc.index("[viking_draugen]")
    end = npc.find("\n[", start + 1)
    draugen_block = npc[start:] if end == -1 else npc[start:end]
    require_text(
        draugen_block,
        ("hitpoints=60", "attack=60", "strength=60", "defence=60",
         "param=attackrate,4", "param=stabdefence,100", "param=slashdefence,100",
         "param=crushdefence,100", "param=magicdefence,500",
         "param=rangedefence,500", "param=elemental_weakness,^element_air",
         "param=elemental_weakness_percent,50", "param=combat_xp_multiplier,1025",
         "param=undead,^true", "param=death_drop,null"),
        "The Fremennik Trials Draugen combat row",
    )

    constants = VIKING_CONSTANT.read_text()
    require_text(
        constants,
        ("^viking_koschei_phase_timeout = 1000", "^viking_draugen_spot_count = 4",
         "^viking_draugen_spot_radius = 20",
         "^viking_draugen_move_delay = 80", "^viking_draugen_lifetime = 1000"),
        "The Fremennik Trials encounter constants",
    )
    require_text(
        _config(VIKING_VARP),
        ("[varp_torirs_viking_draugen_spot]", "[varp_torirs_viking_draugen_active]",
         "[varp_torirs_viking_koschei_active]", "[varp_torirs_viking_koschei_phase]"),
        "The Fremennik Trials private encounter state",
    )

    sigli = VIKING_SIGLI.read_text()
    require_text(
        sigli,
        ("[opheld1,viking_draugen_talisman_uncharged]",
         # OSRS wiki The_Fremennik_Trials?oldid=15360756: "Use the talisman on
         # the exact tile the Draugen is on to fight him" -- no reveal range.
         "if (coord = $target) {",
         "npc_add(map_findsquare(coord, 1, 2, ^map_findsquare_lineofwalk), viking_draugen, ^viking_draugen_lifetime);",
         "map_findsquare($anchor, 0, ^viking_draugen_spot_radius, ^map_findsquare_lineofwalk)",
         "npc_setowner;", "settimer(viking_draugen_move, ^viking_draugen_move_delay);",
         "[timer,viking_draugen_timeout]", "[ai_queue3,viking_draugen]",
         "if (npc_findhero = ^false)", "inv_del(inv, viking_draugen_talisman_uncharged, 1);",
         "inv_add(inv, viking_draugen_talisman, 1);",
         "obj_add_private(coord, viking_draugen_talisman, 1, ^lootdrop_duration, 100);",
         "inv_del(inv, viking_draugen_talisman, 1);", "[proc,viking_draugen_direction]",
         "north-east", "north-west", "south-east", "south-west"),
        "The Fremennik Trials Sigli and Draugen controller",
    )
    # LostCity viking_sigil.rs2 [proc,spawn_draugen_butterfly]: four forest
    # anchors, each searched within radius 20 for the spot.
    for anchor in ("0_42_55_0_52", "0_42_56_32_32", "0_41_56_32_32", "0_42_57_32_32"):
        require(f"return({anchor});" in sigli,
                f"The Fremennik Trials: Draugen anchor {anchor} (LostCity) missing")

    thorvald = VIKING_THORVALD.read_text()
    require_text(
        thorvald,
        ("[oploc2,viking_warrior_ladder]", "~viking_koschei_forbidden_loadout",
         "%varp_torirs_viking_koschei_phase = 0;", "~viking_koschei_spawn(1);",
         "[ai_queue3,viking_enemy1]", "~viking_koschei_spawn(2);",
         "[ai_queue3,viking_enemy2]", "~viking_koschei_spawn(3);",
         "[ai_queue3,viking_enemy3]", "~viking_koschei_spawn(4);",
         "[ai_queue3,viking_enemy4]", "stat_sub(prayer, stat(prayer), 0);",
         "if (stat(hitpoints) <= 1)", "~viking_koschei_finish(false);",
         "~set_viking_thorvald_progress(^thorvald_complete);",
         "inv_add(inv, viking_sword, 1);",
         "obj_add_private(^viking_koschei_upstairs, viking_sword, 1, ^lootdrop_duration, 100);",
         "[proc,viking_koschei_try_safe_death]()(boolean)",
         "[proc,viking_koschei_on_logout]", "[proc,viking_koschei_drop_blocked]()(boolean)",
         "[opheld2,viking_sword]", "if (%varp_viking ! ^viking_complete)",
         "case magic_runes, firemaking_logs, arrowheads"),
        "The Fremennik Trials Thorvald and Koschei controller",
    )
    for form in ("viking_enemy1", "viking_enemy2", "viking_enemy3", "viking_enemy4"):
        marker = f"[ai_queue3,{form}]"
        start = thorvald.index(marker)
        end = thorvald.find("\n[", start + 1)
        block = thorvald[start:] if end == -1 else thorvald[start:end]
        require("if (npc_findhero = ^false)" in block,
                f"The Fremennik Trials: {form} must reject uncredited death")

    require_text(
        VIKING_PEER.read_text(),
        ("[proc,viking_peer_can_deposit_all]()(boolean)", "~wint_is_activity_item($obj)",
         "if (inv_freespace(bank) >= $needed)", "[proc,viking_peer_deposit_all]",
         "inv_moveitem_uncert(inv, bank", "inv_moveitem_uncert(worn, bank"),
        "The Fremennik Trials atomic Peer bank-all",
    )

    citizens = VIKING_CITIZENS.read_text()
    for actor in ("viking_man2", "viking_man3", "viking_man4", "viking_woman2"):
        require(f"[ai_queue3,{actor}]" in citizens,
                f"The Fremennik Trials: missing citizen drop binding for {actor}")
    require_text(
        citizens,
        ("obj_add(npc_coord, bones, 1", "def_int $roll = random(512);",
         "$roll < 100", "bronze_warhammer", "$roll < 170", "iron_warhammer",
         "%varp_viking = ^viking_complete", "viking_sword", "viking_shield", "viking_helmet",
         "$roll < 183", "~randomherb", "copper_ore, 5", "tin_ore, 5", "iron_ore, 5",
         "coal, 1", "steel_bar, 1", "coins, 6", "coins, 15", "coins, 16",
         "coins, 20", "coins, 38", "tinderbox", "vial_empty", "vial_water",
         "bucket_empty", "$roll < 490", "viking_unstrung_lyre", "beer",
         "eye_of_newt", "snape_grass", "jangerberries", "%varp_heroquest = ^hero_complete",
         "blamish_oil", "$roll < 502", "~troll_gem_drop(true)",
         "if (random(128) = 0)", "trail_clue_easy_simple001"),
        "The Fremennik Trials citizen 512-slot and tertiary loot contract",
    )

    require_text(PLAYER_DEATH.read_text(), ("~viking_koschei_try_safe_death",),
                 "The Fremennik Trials safe-death hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~viking_koschei_on_logout;",),
                 "The Fremennik Trials logout hook")
    require_text(PLAYER_DROP.read_text(), ("~viking_koschei_drop_blocked",),
                 "The Fremennik Trials arena drop gate")
    require_text(CRUMBLE_UNDEAD.read_text(),
                 ("if (npc_type = viking_draugen)",
                  "Crumble Undead has no effect on the Draugen."),
                 "The Fremennik Trials Draugen spell exception")

    generated = _config(VIKING_GENERATED_ANIMS)
    for actor in ("viking_enemy1", "viking_enemy2", "viking_enemy3", "viking_enemy4",
                  "viking_draugen", "viking_draugen_safe"):
        require(f"[{actor}]" not in generated,
                f"The Fremennik Trials: authored {actor} must not be duplicated by generated animation config")


def check_horror_from_the_deep() -> None:
    route = HORROR_INTERACTIONS.read_text()
    require_text(
        route,
        ("[oplocu,horror_broken_bridge_left_spot]",
         "[oplocu,horror_broken_bridge_right_spot]", "if ($item ! woodplank)",
         "inv_total(inv, hammer) = 0", "inv_total(inv, nails) < ^horror_bridge_nails_each",
         "inv_del(inv, woodplank, 1);", "inv_del(inv, nails, ^horror_bridge_nails_each);",
         "[oploc1,horror_lighthouse_doorway]", "inv_del(inv, horror_key, 1);",
         "p_teleport(0_38_71_13_51);",
         "[oploc1,horror_bookcase]", "horror_diary1", "horror_diary2",
         "horror_diary3", "[oplocu,horror_lighthouse_cog_broken]",
         "last_useitem = swamp_tar", "last_useitem = molten_glass", "last_useitem = tinderbox",
         "[oplocu,horror_mid_left_door]", "[oplocu,horror_mid_right_door]",
         "$obj = airrune", "$obj = waterrune", "$obj = earthrune",
         "$obj = firerune", "~horror_is_sword($obj)",
         "~horror_is_arrow($obj)", "inv_del(inv, $sword, 1);", "inv_del(inv, $arrow, 1);",
         "case weapon_slash_sword, weapon_stab_sword, weapon_2h_sword",
         "case arrows, arrows_dragon, ammo_ogre_arrow, ammo_training_arrow",
         "[oploc1,horror_far_right_door]", "[opobj3,horror_casket]"),
        "Horror from the Deep route and item consumption",
    )

    npc = _config(HORROR_NPC)
    junior_forms = (
        "horror_dagannoth_jr1", "horror_dagannoth_jr2",
        "horror_dagannoth_jr3", "horror_dagannoth_jr4",
    )
    mother_forms = (
        "horror_dagganoth_aira", "horror_dagganoth_airb",
        "horror_dagganoth_airc", "horror_dagganoth_air",
        "horror_dagganoth_water", "horror_dagganoth_melee",
        "horror_dagganoth_earth", "horror_dagganoth_fire",
        "horror_dagganoth_ranged",
    )
    for actor in junior_forms + mother_forms:
        start = npc.index(f"[{actor}]")
        end = npc.find("\n[", start + 1)
        block = npc[start:] if end == -1 else npc[start:end]
        require_text(
            block,
            ("hitpoints=120", "attack=78", "strength=78", "defence=81",
             "magic=1", "ranged=50", "param=attackrate,4",
             "param=strengthbonus,9", "param=elemental_weakness,^element_earth",
             "param=elemental_weakness_percent,35", "param=death_drop,null"),
            f"Horror from the Deep {actor} combat row",
        )
        if actor in junior_forms:
            require_text(
                block,
                ("param=stabdefence,0", "param=slashdefence,0",
                 "param=crushdefence,0", "param=magicdefence,0",
                 "param=rangedefence,0"),
                f"Horror from the Deep {actor} zero defences",
            )
        else:
            require_text(
                block,
                ("param=stabdefence,150", "param=slashdefence,150",
                 "param=crushdefence,150", "param=magicdefence,50",
                 "param=rangedefence,50", "param=combat_xp_multiplier,1050"),
                f"Horror from the Deep {actor} Mother defences",
            )

    require_text(
        HORROR_CONSTANT.read_text(),
        ("^horror_boss_spawn = 0_39_72_22_34",
         "^horror_boss_exit = 0_39_56_13_54", "^horror_boss_lifetime = 1000",
         "^horror_junior_regen_ticks = 20", "^horror_mother_colour_ticks = 30",
         "^horror_bridge_nails_each = 30"),
        "Horror from the Deep encounter constants",
    )
    require_text(
        _config(HORROR_VARP),
        ("[varp_torirs_horror_boss_active]", "[varp_torirs_horror_magic_element]", "[varp_torirs_horror_reward_book]",
         "scope=temp", "scope=perm"),
        "Horror from the Deep private encounter and reward state",
    )

    encounter = HORROR_ENCOUNTER.read_text()
    require_text(
        encounter,
        ("[queue,horror_spawn_junior]", "npc_add(0_39_72_12_28, horror_dagannoth_jr1, 1000);",
         "npc_setowner;",
         "[timer,horror_timeout]", "settimer(horror_timeout, 1000);",
         "[ai_queue3,horror_dagannoth_jr4]", "if (npc_findhero = ^false)",
         "%varbit_horrorquest = ^horror_defeated_dagjr;",
         "npc_add($start, horror_dagganoth_aira, 1000);",
         "[ai_timer,horror_dagganoth_air]", "~horror_mother_change(horror_dagganoth_water);",
         "[ai_timer,horror_dagganoth_water]", "~horror_mother_change(horror_dagganoth_melee);",
         "[ai_timer,horror_dagganoth_melee]", "~horror_mother_change(horror_dagganoth_earth);",
         "[ai_timer,horror_dagganoth_earth]", "~horror_mother_change(horror_dagganoth_fire);",
         "[ai_timer,horror_dagganoth_fire]", "~horror_mother_change(horror_dagganoth_ranged);",
         "[ai_timer,horror_dagganoth_ranged]", "~horror_mother_change(horror_dagganoth_air);",
         "npc_settimer(30);", "def_int $hit1 = 0;", "def_int $hit2 = 0;",
         "$hit1 = randominc(12);", "$hit2 = randominc(12);",
         "~playerhit_n_ranged(true, $hit1, $duration);",
         "~playerhit_n_ranged(true, $hit2, $duration);",
         "inv_add(inv, horror_casket, 1);",
         "%varbit_horrorquest = ^horror_complete;", "p_teleport(0_39_156_19_17);",
         "stat_advance(magic, 46625);", "stat_advance(strength, 46625);",
         "stat_advance(ranged, 46625);", "~quest_complete_rewards_titled(quest_horrorfromthedeep",
         "[proc,horror_abort]", "[proc,horror_on_logout]", "[proc,horror_on_death]",
         "[proc,horror_mother_prepare_hit]", "case horror_dagganoth_air",
         "%varp_torirs_horror_magic_element = ^element_air", "case horror_dagganoth_water",
         "%varp_torirs_horror_magic_element = ^element_water", "case horror_dagganoth_melee",
         "%varp_torirs_damagetype = ^melee_style", "case horror_dagganoth_earth",
         "%varp_torirs_horror_magic_element = ^element_earth", "case horror_dagganoth_fire",
         "%varp_torirs_horror_magic_element = ^element_fire", "case horror_dagganoth_ranged",
         "%varp_torirs_damagetype = ^ranged_style", "return(0);"),
        "Horror from the Deep owner-private combat and reward controller",
    )

    require_text(
        HORROR_JOSSIK.read_text(),
        ("[opnpc1,horror_lighthousekeeeper_well]", "%varp_torirs_horror_reward_book = 1;",
         "%varp_torirs_horror_reward_book = 2;", "%varp_torirs_horror_reward_book = 3;",
         "~p_choice3_header(\"Saradomin\", 1, \"Zamorak\", 2, \"Guthix\", 3",
         "unfinished_saradominbook", "unfinished_zamorakbook", "unfinished_guthixbook",
         "inv_del(inv, horror_casket, 1);", "[opnpc4,horror_lighthousekeeeper_well]",
         "[proc,horror_has_reward_book]()(boolean)", "saradominbook_complete",
         "zamorakbook_complete", "guthixbook_complete", "inv_total(bank",
         "inv_total(worn"),
        "Horror from the Deep Jossik casket, choice and loss recovery",
    )
    require_text(
        HORROR_GUNNJORN.read_text(),
        ("[opnpc1,gunnjorn]", "~obj_gettotal(horror_key) = 0",
         "inv_add(inv, horror_key, 1);"),
        "Horror from the Deep lighthouse-key issue and replacement",
    )
    require_text(
        HORROR_HIT_FUNNEL.read_text(),
        ("~horror_mother_is_type = true", "~horror_mother_prepare_hit($prepared, $hit_success)"),
        "Horror from the Deep shared hit funnel",
    )
    require_text(
        HORROR_MAGIC.read_text(),
        ("%varp_torirs_horror_magic_element = ~elemental_spell_element($spell);",
         "%varp_torirs_horror_magic_element = ^element_none;"),
        "Horror from the Deep elemental spell latch",
    )
    require_text(PLAYER_DEATH.read_text(), ("~horror_on_death;",),
                 "Horror from the Deep death cleanup hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~horror_on_logout;",),
                 "Horror from the Deep logout cleanup hook")

    generated = _config(HORROR_GENERATED_ANIMS)
    for actor in junior_forms + mother_forms:
        require(f"[{actor}]" not in generated,
                f"Horror from the Deep: authored {actor} must not be duplicated by generated animation config")


def check_monkey_madness_i() -> None:
    require_text(
        MM1_ZOOKNOCK.read_text(),
        ("[opnpcu,mm_zooknock]", "case mm_monkey_dentures", "case gold_bar",
         "case mm_monkey_amulet_mould", "inv_add(inv, mm_enchanted_gold_bar, 1);",
         "case mm_small_ninja_monkey_bones, mm_medium_ninja_monkey_bones",
         "case mm_monkey_talisman", "def_namedobj $talisman = enum(int, namedobj, mm_bones_mapping",
         "inv_total(inv, mm_sigil) = 0", "inv_total(worn, mm_sigil) = 0",
         "inv_total(bank, mm_sigil) = 0", "inv_freespace(inv) < 1",
         "inv_add(inv, mm_sigil, 1);", "Waymottin hands you a replica"),
        "Monkey Madness I Zooknock item chain and Waymottin recovery",
    )
    require_text(
        MM1_GARKOR.read_text(),
        ("case ^garkor_need_correct_disguise", "~mm_wearing_greegree = true",
         "mm_monkey_greegree_for_normal_monkey", "%varbit_118 = ^awowogei_complete_mission",
         "case ^garkor_learned_plan", "%varbit_mm_garkor = ^garkor_joined_10th_squad;",
         "inv_freespace(inv) < 1", "inv_add(inv, mm_sigil, 1);",
         "inv_total(bank, mm_sigil) = 0"),
        "Monkey Madness I disguise, alliance and sigil induction",
    )

    npc = _config(MM1_NPC)
    require_text(
        npc,
        ("[mm_demon]", "hitpoints=170", "attack=170", "strength=170",
         "defence=170", "magic=170", "ranged=1", "param=attackrate,6",
         # The cache's record: no attack bonus (c62b7beded).
         "param=stabattack,0", "param=slashattack,0", "param=strengthbonus,50",
         "param=stabdefence,0", "param=slashdefence,50", "param=crushdefence,0",
         "param=magicdefence,50", "param=rangedefence,0",
         "param=elemental_weakness,^element_fire",
         "param=elemental_weakness_percent,25", "param=combat_xp_multiplier,1075",
         "param=death_drop,null"),
        "Monkey Madness I Jungle Demon exact combat row",
    )
    require_text(
        _config(MM1_VARP),
        ("[varp_torirs_mm_demon_active]", "protect=no", "transmit=no", "scope=temp"),
        "Monkey Madness I private encounter state",
    )

    # RSProx 4565 rebuild (OSRS-Content c62b7beded): the squad and the demon
    # are public npcs tied to their summoner through %mm_attacking_uid (an owned
    # npc turns to its owner on every idle turn), the demon fights through its
    # applayer2 mode on a 6-tick action delay, a gnome hit is exactly 1 and the
    # one that would kill it leaves it at 35, and the kill runs on queue3/5.
    demon = MM1_DEMON.read_text()
    require_text(
        demon,
        ("[opheld2,mm_sigil]", "%varp_mm_main ! ^monkeymadness_completed_ch3",
         "%varbit_mm_garkor ! ^garkor_joined_10th_squad", "~wilderness_level(coord) > 0",
         "~p_choice2_header(\"Yes\", 1, \"No.\", 2, \"Let the sigil teleport you when worn?\")",
         "p_telejump(1_42_143_14_21);", "[proc,mm_demon_spawn_squad]",
         "mm_garkor_final_battle", "mm_zooknock_final_battle",
         "mm_waymottin_final_battle", "mm_bunkwicket_final_battle",
         "mm_bunkdo_final_battle", "mm_carado_final_battle",
         "mm_lumo_final_battle", "mm_karam_final_battle", "mm_bonzara",
         "npc_add($at, $type, 2000);", "npc_add($at, mm_demon, 2000);",
         "%mm_attacking_uid = uid;", "[ai_applayer2,mm_demon]",
         "%npc_action_delay = add(map_clock, 6);", "npc_attackdelay(6);",
         "[proc,mm_demon_gnome_hit]", "npc_statsub(hitpoints, 1, 0);",
         "npc_statheal(hitpoints, 35, 0);",
         "$cast = windwave_casting;", "$cast = waterwave_casting;",
         "$cast = earthwave_casting;", "def_spotanim $cast = firewave_casting;",
         "~mm_footprint_dist(npc_coord, coord) <= 2", "~npc_meleeattack;",
         "[proc,mm_demon_cast]", "randominc(32)",
         "[ai_queue3,mm_demon]", "if (p_finduid($owner) = true)",
         "def_npc_uid $demon = npc_uid;", "%varp_torirs_mm_demon_active = 2;",
         "%varp_mm_main = ^monkeymadness_defeated_demon;",
         "obj_add_private($centre, malicious_ashes, 1",
         "npc_finduid($demon);", "[ai_queue5,mm_demon]", "npc_del;",
         "[timer,mm_demon_monitor]", "[proc,mm_demon_cleanup]",
         "[proc,mm_demon_on_death]", "[proc,mm_demon_on_logout]",
         "[opnpc1,mm_garkor_final_battle]", "[opnpc1,mm_zooknock_final_battle]",
         "[opnpc1,mm_bonzara]"),
        "Monkey Madness I owner-private final battle controller",
    )
    require(demon.count("~mm_squad_add(") == 9,
            "Monkey Madness I: final battle must spawn all nine support actors")

    require_text(
        MM1_NARNODE.read_text(),
        ("[label,mm_narnode_reward]", "if (inv_freespace(inv) < 3)",
         "inv_add(inv, coins, 10000);", "inv_add(inv, diamond, 3);",
         "[queue,mm_quest_complete]", "%varp_mm_main = ^monkeymadness_complete;",
         "~quest_complete_rewards(quest_monkeymadness1"),
        "Monkey Madness I Narnode reward and completion",
    )
    require_text(
        MM1_DAERO.read_text(),
        ("[label,daero_training]", "%varp_mm_main = ^monkeymadness_complete_training;",
         "stat_advance(attack, 200000);", "stat_advance(defence, 200000);",
         "stat_advance(strength, 350000);", "stat_advance(hitpoints, 350000);",
         "stat_advance(attack, 350000);", "stat_advance(defence, 350000);",
         "stat_advance(strength, 200000);", "stat_advance(hitpoints, 200000);"),
        "Monkey Madness I optional Daero training split",
    )
    require_text(PLAYER_DEATH.read_text(), ("~mm_demon_on_death;",),
                 "Monkey Madness I death cleanup hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~mm_demon_on_logout;",),
                 "Monkey Madness I logout cleanup hook")
    require("[mm_demon]" not in _config(MM1_GENERATED_ANIMS),
            "Monkey Madness I: authored Jungle Demon must not be duplicated by generated animation config")


def check_haunted_mine() -> None:
    require_text(
        HMQ_ZEALOT.read_text(),
        ("[opnpc1,saradominist_zealot]", "%varp_priestperil < ^priestperil_complete",
         "[opnpc3,saradominist_zealot]",
         "inv_total(bank, hauntedmine_lift_key) > 0", "inv_freespace(inv) < 1",
         "obj_add_private(npc_coord, hauntedmine_lift_key, 1"),
        "Haunted Mine Zealot requirements and key recovery",
    )
    require_text(
        HMQ_DUNGEON.read_text(),
        ("[oploc1,glowing_mushroom]", "[oploc1,glowing_mushroom2]",
         "settimer(hmq_fungus_monitor, 1);", "[opheld5,glowing_fungus]",
         "obj_add_private(coord, ashes, 1", "[proc,hmq_inside_mine]()(boolean)",
         "%varbit_hauntedmine_endcart_fungus = 0;", "Oh dear, the mine cart seems to have sunk.",
         "How useful, it's come right back to where it started.",
         "[proc,hmq_levers_correct]()(boolean)", "[oploc1,hauntedmine_lift_valve]",
         "[oplocu,hauntedmine_lift_valve]", "last_useitem ! hauntedmine_lift_key", "hauntedmine_cheeky_ghost",
         "settimer(hmq_lift_ghost, ^hmq_lift_race_ticks);", "[timer,hmq_lift_ghost]",
         "%varbit_hauntedmine_liftpoweredonce = 1;", "cleartimer(hmq_lift_ghost);"),
        "Haunted Mine fungus, cart and valve/lift route",
    )
    require_text(
        HMQ_CONSTANT.read_text(),
        ("^hmq_lift_race_ticks = 80", "^hmq_daythroom_min",
         "^hmq_daythroom_max", "^hmq_dayth_shift_1", "^hmq_dayth_shift_8",
         "^hmq_crystalroom_min", "^hmq_crystalroom_max"),
        "Haunted Mine encounter coordinates and calibrated race",
    )
    npc = _config(HMQ_NPC)
    require_text(
        npc,
        ("[hauntedmine_boss_ghost]", "hitpoints=100", "attack=70", "strength=70",
         "defence=100", "magic=1", "ranged=1", "param=attackrate,4",
         "param=stabdefence,5", "param=slashdefence,5", "param=crushdefence,5",
         "param=magicdefence,-5", "param=rangedefence,5",
         "param=elemental_weakness,^element_air",
         "param=elemental_weakness_percent,25", "param=undead,^true",
         "param=death_drop,null"),
        "Haunted Mine exact Treus Dayth combat row",
    )
    require_text(
        _config(HMQ_VARP),
        ("[varp_torirs_hmq_dayth_active]", "[varp_torirs_hmq_dayth_crane_cd]", "protect=no",
         "transmit=no", "scope=temp"),
        "Haunted Mine private encounter state",
    )
    dayth = HMQ_DAYTH.read_text()
    require_text(
        dayth,
        ("[opnpc1,hauntedmine_boss_key]", "npc_add(^hmq_dayth_key_coord, hauntedmine_boss_ghost, 2000);",
         "npc_setowner;", "[ai_timer,hauntedmine_boss_ghost]", "randominc(15)",
         "%varbit_prayer_protectfrommissiles = ^true", "randominc(8)",
         "%varbit_prayer_protectfrommelee = ^true", "[proc,hmq_dayth_shift]",
         "if (npc_stat(hitpoints) <= 25)", "[timer,hmq_dayth_hazards]",
         "crane_posessed_mine", "randominc(10)", "[proc,hmq_on_dayth_track]()(boolean)",
         "randominc(9)", "[ai_queue3,hauntedmine_boss_ghost]",
         "def_npc_uid $dead_dayth = npc_uid;", "%varp_hauntedmine = ^hmq_dayth_killed;",
         "stat(crafting) < ^hmq_req_crafting",
         "if (random(90) = 0)", "trail_clue_beginner", "[proc,hmq_dayth_cleanup]",
         "[proc,hmq_dayth_on_death]", "[proc,hmq_dayth_on_logout]",
         "inv_total(bank, hauntedmine_reward_key) > 0", "obj_add_private(npc_coord, hauntedmine_reward_key, 1",
         "[oploc1,hauntedmine_rewarddoor_l]", "[oploc1,hauntedmine_rewarddoor_r]",
         "~door_selfstage_open;", "[oploc1,crystalcorner]", "stat(crafting) < ^hmq_req_crafting",
         "inv_add(inv, crystalshard_necklace_unstrung, 1);",
         "stat_advance(strength, ^hmq_reward_strength_xp);"),
        "Haunted Mine owner-private Treus, machinery, loot and shard controller",
    )
    require("~ring_of_recoil_check" not in dayth,
            "Haunted Mine: Treus damage must not permit ring recoil")
    require_text(
        HMQ_STRINGING.read_text(),
        ("case crystalshard_necklace_unstrung", "[opheldu,crystalshard_necklace_unstrung]",
         '"You carefully string the shard of crystal."', "inv_del(inv, ball_of_wool, 1);",
         "inv_add(inv, crystalshard_necklace, 1);"),
        "Haunted Mine salve amulet stringing",
    )
    require_text(PLAYER_DEATH.read_text(), ("~hmq_dayth_on_death;",),
                 "Haunted Mine death cleanup hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~hmq_dayth_on_logout;",),
                 "Haunted Mine logout cleanup hook")
    require_text(PLAYER_LOGIN.read_text(), ("~hmq_fungus_login;",),
                 "Haunted Mine fungus login monitor")
    require("[hauntedmine_boss_ghost]" not in _config(HMQ_GENERATED_ANIMS),
            "Haunted Mine: authored Treus must not be duplicated by generated animation config")


def check_troll_romance() -> None:
    # Rebuilt from RSProx index 4456 (2026-11-02): docs/rsprox-analysis/quests/troll_romance.md.
    # Arrg's combat numbers are the fight audit's (trollromance_arrg_fight.rs2), pinned by
    # what is structural here; the pages and the challenge are trollromance_arrg.rs2.
    require_text(
        TROLLLOVE_CONSTANT.read_text(),
        ("^troll_love_slide_agility = 28", "^troll_love_arrg_spawn = 0_45_56_29_27",
         "^troll_love_arena_player = 0_45_56_32_27",
         "^troll_love_arena_min", "^troll_love_arena_max"),
        "Troll Romance encounter constants",
    )
    require("[trollromance_arrg_attackable]" in _config(TROLLLOVE_NPC),
            "Troll Romance: Arrg's combat row")
    # His reach, his hunt and his death clock (4456: no swing from 2 or 4 tiles; the duel
    # hands him the player on A+1; his "Arrg!" and the stage with the death animation).
    require_text(
        _config(TROLLLOVE_NPC),
        ("param=attackrange,1", "huntmode=none", "death_delay=0", "param=attackrate,4"),
        "Troll Romance: Arrg's reach, hunt and death clock (4456 [2071..2266])",
    )
    require_text(
        TROLLLOVE_CONSTANT.read_text(),
        ("^troll_love_arrg_rock_endtime = 47", "^troll_love_arrg_rock_max = 30"),
        "Troll Romance: Arrg's rock (4456 [2076], [2087]; the wiki's max)",
    )
    require_text(
        _config(TROLLLOVE_VARP),
        ("[varp_torirs_troll_love_arrg_active]", "[varp_torirs_troll_love_sled_riding]",
         "protect=no", "transmit=no", "scope=temp"),
        "Troll Romance private session state",
    )
    require_text(
        TROLLLOVE_ARRG.read_text(),
        ('"Ehh, Excuse me... Mr. Troll, sir, "', "\"But not in front of the lady, let's take it outside.\"",
         "[proc,trollromance_arrg_arena]", "p_teleport(^troll_love_arena_player);",
         "npc_add(^troll_love_arrg_spawn, trollromance_arrg_attackable",
         "npc_setowner;", "%varbit_current_hint_arrow = 7;", "hint_stop;", "hint_npc;",
         "queue(trollromance_arrg_engage, 1, npc_uid);"),
        "Troll Romance challenge: Arrg added in the arena on the last page's click (4456 [2071])",
    )
    require("This is not a safe death" not in TROLLLOVE_ARRG.read_text(),
            "Troll Romance: no confirm menu before the arena (4456 [2071])")
    arrg = TROLLLOVE_ARRG_FIGHT.read_text()
    require_text(
        arrg,
        ("[ai_queue3,trollromance_arrg_attackable]",
         "%varp_troll_love = ^troll_love_defeated_arrg;",
         "[timer,trollromance_arrg_monitor]", "[proc,trollromance_arrg_cleanup]",
         "[proc,trollromance_on_death]", "[proc,trollromance_on_logout]"),
        "Troll Romance owner-private Arrg lifecycle",
    )
    require_text(
        arrg,
        ("[queue,trollromance_arrg_engage]", "p_opnpc(2);",
         "[ai_queue4,trollromance_arrg_attackable]", "npc_attackplayer;", "npc_attackdelay(4);",
         "[ai_opplayer2,trollromance_arrg_attackable]", "sound_synth(warhammer_crush, 1, 0);",
         "npc_anim(troll_rock_throw_lefthand, 0);", "sound_area(troll_throw_rock, 0, npc_coord, 10);",
         "projanim_pl_raw(npc_coord, uid, troll_rock_travel, 146, 146, 31, ^troll_love_arrg_rock_endtime, 8, 128);",
         "sound_area(stone_impact, 0, coord, 10);", 'npc_say("Arrg!");', "npc_delay(1);"),
        "Troll Romance: Arrg's swings and death as recorded (4456 [2072], [2076], [2081], [2087], [2264], [2266])",
    )
    for guess in ('mes("Arrg!")', "tired of waiting", "spotanim_npc(troll_rock_launch",
                  "troll_love_arrg_prayer_penetrate", "troll_love_arrg_ranged_accuracy_scale",
                  "npc_facesquare(coord)", "[ai_timer,trollromance_arrg_attackable]"):
        require(guess not in arrg,
                f"Troll Romance: {guess} is in neither 4456 nor the wiki (trollromance_arrg_fight.rs2)")
    require("@troll_drop_table" not in arrg,
            "Troll Romance: Arrg must not use the public generic troll table")
    require_text(
        TROLLLOVE_SLED.read_text(),
        ('mes_spam("You make some sled wax.");', "inv_setslot(inv, $bucket_slot, trollromance_wax, 1);",
         "inv_setslot(inv, $sled_slot, trollromance_toboggon_waxed, 1);",
         "stat(agility) < ^troll_love_slide_agility",
         "[opheld2,trollromance_toboggon_waxed]", "sound_synth(equip_fun, 0, 0);",
         "[timer,trollromance_sled_monitor]",
         "inv_del(worn, trollromance_toboggon_waxed, 1);", "[proc,trollromance_on_login]"),
        "Troll Romance wax, slide and sled-loss route (4456 [1026], [1033], [1454], [1696])",
    )
    require_text(
        TROLLLOVE_DUNSTAN.read_text(),
        ('"Talk about a quest."', "@trollromance_dunstan;"),
        "Troll Romance: Dunstan's quest menu (4456 [902])",
    )
    require_text(
        TROLLLOVE_BURTHORPE.read_text(),
        ("%varp_troll_love = ^troll_love_learnt_about_trollweiss;",
         "%varp_troll_love = ^troll_love_bring_dunstan_materials;",
         "inv_add(inv, trollromance_toboggon, 1);",
         "%varp_troll_love = ^troll_love_dunstan_made_sled;"),
        "Troll Romance: Tenzing and Dunstan's sled (4456 [857], [984], [994])",
    )
    require_text(
        TROLLLOVE_UG.read_text(),
        ("inv_del(inv, trollromance_rare_flower, 1);",
         "~trollromance_give_or_drop(uncut_diamond);",
         "obj_add_private(coord, $item, 1, ^lootdrop_duration, ^lootdrop_duration);",
         '"8,000 Agility XP|4,000 Strength XP|7 Uncut Gems"',
         "stat_advance(agility, 80000);", "stat_advance(strength, 40000);"),
        "Troll Romance flower and reward (4456 [1992], [2491])",
    )
    require_text(PLAYER_DEATH.read_text(), ("~trollromance_on_death;",),
                 "Troll Romance death cleanup hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~trollromance_on_logout;",),
                 "Troll Romance logout cleanup hook")
    require_text(PLAYER_LOGIN.read_text(), ("~trollromance_on_login;",),
                 "Troll Romance login sled monitor")
    require("[trollromance_arrg_attackable]" not in _config(TROLLLOVE_GENERATED_ANIMS),
            "Troll Romance: authored Arrg must not be duplicated by generated animation config")


def check_in_search_of_the_myreque() -> None:
    require_text(
        ROUTEQUEST_CONSTANT.read_text(),
        ("^routequest_agility_req = 25", "^routequest_pouch_charges = 5",
         "^routequest_boat_fee = 10", "^routequest_nails_per_rung = 75",
         "^routequest_mortton_boat_land", "^routequest_hollows_boat_land",
         "^routequest_chamber_outside", "^routequest_hound_lifetime = 500"),
        "In Search of the Myreque route constants",
    )
    require_text(
        _config(ROUTEQUEST_NPC),
        ("[skeleton_hellhound]", "hitpoints=55", "attack=70", "strength=110",
         "defence=100", "magic=1", "ranged=1", "param=attackrate,4",
         "param=damagetype,^crush_style", "param=stabdefence,0",
         "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0",
         "param=rangedefence,0", "param=elemental_weakness,^element_earth",
         "param=elemental_weakness_percent,35", "param=death_drop,null"),
        "In Search of the Myreque exact Skeleton Hellhound row",
    )
    require("param=undead" not in _config(ROUTEQUEST_NPC),
            "In Search of the Myreque: Skeleton Hellhound must not be undead")
    require_text(
        _config(ROUTEQUEST_VARP),
        ("[varp_torirs_routequest_hound_active]", "[varp_torirs_routequest_hound_death]",
         "protect=no", "transmit=no", "scope=temp"),
        "In Search of the Myreque private encounter state",
    )
    route = ROUTEQUEST_ROUTE.read_text()
    require_text(
        route,
        ("stat(agility) < ^routequest_agility_req", "[opnpc1,route_cyreg_paddlehorn]",
         "inv_total(inv, steel_longsword) < 1", "inv_total(inv, steel_sword) < 2",
         "%varp_routequest = ^routequest_boatman_agreed", "inv_total(inv, druid_pouch) < ^routequest_pouch_charges",
         "inv_del(inv, woodplank, ^routequest_boat_planks);",
         "[oploc1,route_rowboat_mortton]", "[oploc2,route_rowboat_mortton]",
         "inv_total(worn, ring_of_charos_unlocked) = 0", "inv_del(inv, coins, ^routequest_boat_fee);",
         "[oploc1,route_rowboat_hollows]", "[oploc1,swamp_bridge1]",
         "inv_del(inv, nails, ^routequest_nails_per_rung);", "[proc,routequest_cross_rung]",
         "[opnpc1,route_curpile_fyod]", "[proc,routequest_curpile_challenge]",
         "~routequest_boat_trip(^routequest_hollows_boat_land, swamp_boatjourney);",
         "[oploc1,freedomfighterentrancel]", "[oploc1,freedomfighterundergroundentrancel]"),
        "In Search of the Myreque Cyreg, boat, bridge and Curpile route",
    )
    hideout = ROUTEQUEST_HIDEOUT.read_text() + "\n" + ROUTEQUEST_HOUND.read_text()
    require_text(
        hideout,
        ("[proc,routequest_veliaf]", "getbit_range(%varp_torirs_routequest_myreque_bits",
         "inv_del(inv, steel_longsword, 1);", "inv_del(inv, steel_sword, 2);",
         "inv_del(inv, steel_mace, 1);", "inv_del(inv, steel_warhammer, 1);",
         "inv_del(inv, steel_dagger, 1);", "%varp_routequest = ^routequest_ambush;",
         "%varbit_thsfm_vanstrom_hide = 1;", "npc_add(^routequest_hound_spawn, skeleton_hellhound",
         "npc_setowner;", "npc_setmode(opplayer2);", "[ai_queue3,skeleton_hellhound]",
         "%varp_routequest = ^routequest_saved_myreque;", "It drops nothing",
         "[timer,routequest_hound_monitor]", "[proc,routequest_hound_cleanup]",
         "[proc,routequest_on_death]", "%varp_torirs_routequest_hound_death = 1;",
         "[proc,routequest_on_logout]", "[proc,routequest_on_login]",
         "inzone(^routequest_chamber_min, ^routequest_chamber_max, coord) = true",
         "[oploc1,thrttavernbasementfalsewall]", "[oploc1,thrttavernbasementladder]",
         "[oploc1,thrt_tavern_trap_door]", "[opnpc1,canafis_stranger]",
         "stat_advance(attack, 6000);", "stat_advance(defence, 6000);",
         "stat_advance(strength, 6000);", "stat_advance(hitpoints, 6000);",
         "stat_advance(crafting, 6000);"),
        "In Search of the Myreque member, Hellhound, escape and reward route",
    )
    require("obj_add" not in hideout,
            "In Search of the Myreque: Skeleton Hellhound must have no loot path")
    # The hound is a melee monster (wiki Skeleton_Hellhound oldid 15199509: crush,
    # speed 4, max hit 12): it swings through the default [ai_opplayer2,_]. Its own
    # [ai_opplayer2] that only set applayer2 (no [ai_applayer2] handler) spent every
    # swing on a mode change (seam applayer2_npcs_that_never_swing, b56).
    hound = ROUTEQUEST_HOUND.read_text()
    require("[ai_opplayer2,skeleton_hellhound]" not in hound
            and "[ai_spawn,skeleton_hellhound]" not in hound
            and "npc_setmode(applayer2);" not in hound,
            "In Search of the Myreque: the Skeleton Hellhound must not be put in the ranged applayer2 mode")
    require_text(
        ROUTEQUEST_MYREQUE2.read_text(),
        ("%varp_routequest < ^routequest_complete", "~routequest_veliaf;",
         "~routequest_polmafi;", "~routequest_ivan;"),
        "In Search of the Myreque additive In Aid NPC dispatch",
    )
    require_text(PLAYER_DEATH.read_text(),
                 ("~routequest_on_death;", "$death_coord = ^routequest_chamber_outside;"),
                 "In Search of the Myreque outside-room grave hook")
    require_text(PLAYER_LOGOUT.read_text(), ("~routequest_on_logout;",),
                 "In Search of the Myreque logout cleanup hook")
    require_text(PLAYER_LOGIN.read_text(), ("~routequest_on_login;",),
                 "In Search of the Myreque login reconciliation hook")
    require({"varp_torirs_routequest_hound_active", "varp_torirs_routequest_hound_death"}
            <= our_names("varp"),
            "In Search of the Myreque: private varps missing from pack/<rev>/varp.names")


def _npc_block(text: str, name: str) -> list[str]:
    """The `key=value` lines of one `[name]` block of a .npc file."""
    lines: list[str] = []
    inside = False
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("[") and line.endswith("]"):
            inside = line == f"[{name}]"
            continue
        if inside and line and not line.startswith("//"):
            lines.append(line)
    return lines


def check_contact() -> None:
    """Contact!'s Giant Scarab is a real level-191 fight (sampler b53 round 3:
    with no block it fought on npc_default.npc's 10 hp and died in 7 ticks).
    Wiki Giant_Scarab_(Contact!) oldid 15328051; summons Locust_rider oldid
    15281959 / Scarab_Mage oldid 15281960 (the Contact! versions, ids 799-801)."""
    npc = _config(CONTACT_NPC)
    boss = _npc_block(npc, "contact_scarab_boss")
    for line in ("hitpoints=130", "attack=169", "strength=190", "defence=169",
                 "ranged=190", "huntmode=aggressive", "param=attackrate,4",
                 "param=damagetype,^stab_style", "param=strengthbonus,0",
                 "param=rangebonus,0", "param=stabdefence,70", "param=slashdefence,99",
                 "param=crushdefence,99", "param=magicdefence,159",
                 "param=rangedefence,103", "param=poison_severity,41",
                 "param=death_drop,null"):
        require(line in boss, f"Contact!: [contact_scarab_boss] lacks `{line}`")
    for name, needles in (
        ("contact_locust_bow_b", ("hitpoints=20", "attack=90", "strength=90", "defence=20",
                                  "ranged=90", "param=attackrate,6",
                                  "param=damagetype,^ranged_style", "param=rangeattack,80")),
        ("contact_locust_lance_b", ("hitpoints=20", "attack=90", "strength=90", "defence=20",
                                    "param=attackrate,4", "param=damagetype,^crush_style",
                                    "param=strengthbonus,30")),
        ("contact_insectoid_mage_b", ("hitpoints=20", "attack=90", "strength=90", "defence=10",
                                      "magic=70", "param=attackrate,15",
                                      "param=damagetype,^magic_style", "param=magic_maxhit,17")),
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Contact!: [{name}] lacks `{line}`")
    scarab = CONTACT_SCARAB.read_text()
    require_text(
        scarab,
        ("[proc,contact_spawn_scarab](int $handle)",
         "npc_add($spot, contact_scarab_boss, 3000);",
         "contact_insectoid_mage_b, 3000);", "contact_locust_lance_b, 3000);",
         "contact_locust_bow_b, 3000);",
         "[opnpc2,contact_scarab_boss]", "[opnpc2,contact_insectoid_mage_b]",
         "[opnpc2,contact_locust_lance_b]", "[opnpc2,contact_locust_bow_b]",
         "[ai_opplayer2,contact_scarab_boss]", "if (npc_range(coord) <= 1) {",
         "~npc_meleeattack;", "~npc_rangeattack;", "~contact_scarab_mystic_poison;",
         "[proc,contact_scarab_mystic_poison]",
         "The vast scarab clacks its mandibles and you are mystically poisoned",
         "%varp_poison = npc_param(poison_severity);",
         "[ai_opplayer2,contact_locust_bow_b]", "[ai_opplayer2,contact_insectoid_mage_b]",
         "~npc_generic_magicattack;",
         "[ai_queue3,contact_scarab_boss]", "obj_add($spot, contact_keris, 1, ^lootdrop_duration);",
         "%varbit_contact = ^contact_scarab_killed;", "~npc_default_death;",
         "npc_type = contact_insectoid_mage_b | npc_type = contact_locust_lance_b | npc_type = contact_locust_bow_b"),
        "Contact! Giant Scarab fight",
    )
    for dungeon_form in ("contact_insectoid_mage, ", "contact_locust_lance, ", "contact_locust_bow, "):
        require(dungeon_form not in scarab,
                f"Contact!: the fight spawns the dungeon form `{dungeon_form.strip(', ')}`, not the Contact! summon")
    require_text(
        CONTACT_DUNGEON.read_text(),
        ("[proc,contact_enter_private_chasm]", "~map_instance_from_square(^contact_chasm_template);",
         "~contact_spawn_scarab($handle);"),
        "Contact! owner-private chasm",
    )


def check_anothersliceofham() -> None:
    """Another Slice of H.A.M.'s tower pair and Sigmund are real fights (with no
    block they fought on npc_default.npc's 10 hp). Wiki H.A.M._Mage oldid
    15199436, H.A.M._Archer oldid 15199383, Sigmund oldid 15285834 (Another
    Slice of H.A.M. version, level 64)."""
    npc = _config(SLICE_NPC)
    for name, needles in (
        ("slice_ham_mage", ("hitpoints=35", "defence=30", "magic=30", "huntmode=aggressive",
                            "param=attackrate,10", "param=damagetype,^magic_style",
                            "param=magicattack,8", "param=magic_maxhit,4",
                            "param=stabdefence,5", "param=slashdefence,5",
                            "param=crushdefence,0", "param=death_drop,null")),
        ("slice_ham_archer", ("hitpoints=35", "defence=30", "ranged=30", "huntmode=aggressive",
                              "param=attackrate,10", "param=damagetype,^ranged_style",
                              "param=rangeattack,0", "param=stabdefence,5",
                              "param=slashdefence,5", "param=death_drop,null")),
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Another Slice of H.A.M.: [{name}] lacks `{line}`")
    for name in ("slice_sigmund_showdown", "slice_sigmund_melee", "slice_sigmund_ranged",
                 "slice_sigmund_magic", "slice_sigmund_noprayer"):
        block = _npc_block(npc, name)
        for line in ("hitpoints=70", "attack=55", "strength=55", "defence=44",
                     "huntmode=aggressive", "param=attackrate,4",
                     "param=damagetype,^crush_style", "param=magicattack,8",
                     "param=death_drop,null"):
            require(line in block, f"Another Slice of H.A.M.: [{name}] lacks `{line}`")
    require_text(
        SLICE_HAMMAGE.read_text(),
        # The tower pair's swings were rebuilt to RSProx index 4524 (5f350740bc):
        # cast on the swing, projectile + damage on npc_queue 6 three ticks later.
        ("[ai_opplayer2,slice_ham_mage]\nnpc_anim(human_caststrike_staff, 0);",
         "spotanim_npc(fireblast_casting, 92, 0);",
         "[ai_opplayer2,slice_ham_archer]\nnpc_anim(slice_ham_agent_arrow_launch, 0);",
         "npc_queue(6, uid, 3);",
         "[ai_queue6,slice_ham_mage]",
         "~npc_player_hit_roll(^magic_style) = true",
         "randominc(npc_param(magic_maxhit))",
         "[ai_queue6,slice_ham_archer]",
         "randominc(~npc_ranged_maxhit)",
         "[proc,slice_ham_hit](int $style, int $damage)"),
        "Another Slice of H.A.M. slice_hammage.rs2",
    )


def check_ascent_of_arceuus() -> None:
    """The Ascent of Arceuus: the five Tormented Souls and the Trapped Soul are
    real fights (with no block they fought on npc_default.npc's 10 hp and died in
    a tick). Wiki Tormented_Soul oldid 15329160 (ids 8512/8513), Trapped_Soul
    oldid 15215953 (id 8514). They do not hunt (RSProx 4426): the locs script
    sets opplayer2 on the player who woke them."""
    npc = _config(ASCENT_NPC)
    for name, needles in (
        ("arcquest_ghost1", ("hitpoints=20", "attack=16", "strength=12", "defence=10",
                             "huntmode=none", "param=attackrate,4",
                             "param=damagetype,^crush_style", "param=strengthbonus,0",
                             "param=death_drop,null")),
        ("arcquest_ghost2", ("hitpoints=20", "attack=16", "strength=12", "defence=10",
                             "huntmode=none", "param=attackrate,4",
                             "param=damagetype,^crush_style", "param=strengthbonus,0",
                             "param=death_drop,null")),
        ("arcquest_soul", ("hitpoints=30", "attack=25", "strength=29", "defence=20",
                           "huntmode=none", "param=attackrate,4",
                           "param=damagetype,^crush_style", "param=strengthbonus,0",
                           "param=death_drop,bones")),
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Ascent of Arceuus: [{name}] lacks `{line}`")
    require_text(
        ASCENT_LOCS.read_text(),
        ("[opnpc2,arcquest_ghost1]", "[opnpc2,arcquest_ghost2]", "[opnpc2,arcquest_soul]",
         "@player_combat_start;", "npc_setmode(opplayer2);", "[ai_queue3,arcquest_ghost1]", "[ai_queue3,arcquest_ghost2]",
         "[ai_queue3,arcquest_soul]", "~aoa_ghost_died;", "npc_add(^aoa_soul_coord, arcquest_soul, 500);",
         "npc_setowner;", "~map_instance_from_square(^aoa_tower_template);",
         "~aoa_spawn_tower_cast($handle);"),
        "Ascent of Arceuus fights",
    )


def check_dreammentor() -> None:
    """Dream Mentor's dream bosses are real fights (The Everlasting, The
    Untouchable, The Illusive and A Doubt spawned on npc_default.npc's 10 hp and
    died in a tick; only The Inadequacy had a block). Wiki The_Everlasting
    oldid 15199540, The_Untouchable 15199541, The_Illusive 15199542, A_Doubt
    15199544, The_Inadequacy 15292423 (cache stat1..4 = attack/defence/
    strength/hitpoints agree page for page)."""
    npc = _config(DREAMMENTOR_NPC)
    for name, needles in (
        ("dream_everlasting", ("hitpoints=230", "attack=187", "strength=231", "defence=120",
                               "huntmode=aggressive", "param=attackrate,6",
                               "param=damagetype,^crush_style", "param=death_drop,null")),
        ("dream_untouchable", ("hitpoints=90", "attack=187", "strength=255", "defence=434",
                               "param=attackrate,6", "param=damagetype,^crush_style",
                               "param=death_drop,null")),
        ("dream_illusive", ("hitpoints=144", "attack=72", "strength=71", "defence=105",
                            "huntmode=aggressive", "param=attackrate,6",
                            "param=damagetype,^crush_style", "param=death_drop,null")),
        ("dream_razorbeast", ("hitpoints=59", "attack=72", "strength=58", "defence=85",
                              "huntmode=aggressive", "param=attackrate,6",
                              "param=strengthbonus,16", "param=death_drop,bones")),
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Dream Mentor: [{name}] lacks `{line}`")
    require("huntmode=aggressive" not in _npc_block(npc, "dream_untouchable"),
            "Dream Mentor: The Untouchable is aggressive (the wiki says it is not)")
    dream = DREAMMENTOR_DREAM.read_text()
    require_text(
        dream,
        ("[opnpc2,dream_inadequacy]", "[opnpc2,dream_everlasting]", "[opnpc2,dream_untouchable]",
         "[opnpc2,dream_illusive]", "[opnpc2,dream_razorbeast]",
         "[ai_queue3,dream_inadequacy]\nif (npc_findhero = true) {\n    queue(dreammentor_boss_down, 3, 1);",
         "[ai_queue3,dream_illusive]\nif (npc_findhero = true) {\n    queue(dreammentor_boss_down, 3, 4);",
         "[queue,dreammentor_boss_down](int $stage)",
         "[ai_applayer2,dream_inadequacy]", "[ai_opplayer2,dream_inadequacy]",
         "npc_add(~dreammentor_arena_at($handle, 32, 30), dream_everlasting, 1000);",
         "npc_add(~dreammentor_arena_at($handle, 32, 30), dream_untouchable, 1000);",
         "npc_add(~dreammentor_arena_at($handle, 32, 30), dream_illusive, 1000);",
         "map_instance_from_square(^dreammentor_arena_coord)",
         "[proc,dreammentor_on_damage](int $dealt)", "npc_queue(4, 0, 4);"),
        "Dream Mentor dreammentor_dream.rs2",
    )
    # An npc script may not suspend a player: the death handlers only queue.
    for body in dream.split("[ai_queue3,")[1:]:
        head = body.split("\n\n", 1)[0]
        require("mesbox" not in head and "p_teleport" not in head and "p_delay" not in head,
                "Dream Mentor: an [ai_queue3] death handler suspends or moves the player")


def check_swansong() -> None:
    """Swan Song's Sea Troll Queen and level-79 sea trolls are real fights
    (sampler matthew-mbp-m4-b54 round 4: with no block they fought on
    npc_default.npc's 10 hp and the Queen died to one Fire Blast). Wiki
    Sea_Troll_Queen oldid 15215925, Sea_troll oldid 15329222 (Level 79, id
    4308); Swan_Song oldid 15359363 for the untimed ambush and the fixed Queen."""
    npc = _config(SWANSONG_NPC)
    queen = _npc_block(npc, "swan_seatroll_queen")
    for line in ("hitpoints=200", "attack=100", "strength=70", "defence=100", "magic=150",
                 "ranged=1", "huntmode=aggressive", "wanderrange=0",
                 "param=attackrange,10", "param=attackrate,4",
                 "param=damagetype,^crush_style", "param=crushattack,100",
                 "param=strengthbonus,40", "param=magic_maxhit,37",
                 "param=stabdefence,20", "param=slashdefence,40", "param=crushdefence,40",
                 "param=magicdefence,40", "param=rangedefence,0",
                 "param=proj_travel,waterwave_travel", "param=death_drop,null"):
        require(line in queen, f"Swan Song: [swan_seatroll_queen] lacks `{line}`")
    troll = _npc_block(npc, "swan_troll_ambush")
    for line in ("hitpoints=100", "attack=60", "strength=60", "defence=60",
                 "huntmode=aggressive", "param=attackrate,3", "param=damagetype,^crush_style",
                 "param=strengthbonus,0", "param=death_drop,bones"):
        require(line in troll, f"Swan Song: [swan_troll_ambush] lacks `{line}`")
    require_text(
        SWANSONG_CONSTANT.read_text(),
        ("^ssq_fight_duration = 3000", "^ssq_queen_melee_maxhit = 16",
         "^ssq_queen_prayer_drain = 21", "^ssq_trolls_needed = 3"),
        "Swan Song constants",
    )
    colony = SWANSONG_COLONY.read_text()
    require_text(
        colony,
        ("if (%varbit_swansong = ^ssq_ready_to_fight) {\n    ~ssq_spawn_entrance_ambush;",
         "[proc,ssq_spawn_entrance_ambush]",
         "if (npc_find(^ssq_entrance_ambush_coord, swan_troll_ambush, 10, 0) = true) {",
         "def_int $owed = calc(^ssq_trolls_needed - %varbit_swansong_trolls);",
         "npc_add(^ssq_entrance_ambush_coord, swan_troll_ambush, ^ssq_fight_duration);",
         "npc_add(movecoord(^ssq_entrance_ambush_coord, 2, 0, 1), swan_troll_ambush, ^ssq_fight_duration);",
         "npc_add(movecoord(^ssq_entrance_ambush_coord, -1, 0, 2), swan_troll_ambush, ^ssq_fight_duration);",
         "[opnpc2,swan_troll_ambush]", "[ai_queue3,swan_troll_ambush]",
         "%varbit_swansong = ^ssq_trolls_beaten;",
         "npc_add(^ssq_fish_coord, swan_troll_ambush, ^ssq_fight_duration);",
         "~ssq_queen_ensure;"),
        "Swan Song entrance ambush",
    )
    require("swan_troll_ambush, 50);" not in colony,
            "Swan Song: a sea troll is added for 50 ticks again (wiki: the ambush and the fishing troll stay until killed)")
    require("%varbit_swansong_ambush = 0) {" not in colony,
            "Swan Song: the one-shot ambush flag gates the spawn again (a despawned ambush soft-locks stage 40)")
    finale = SWANSONG_FINALE.read_text()
    require_text(
        finale,
        ("[proc,ssq_queen_ensure]",
         "npc_add(^ssq_queen_coord, swan_seatroll_queen, ^ssq_fight_duration);",
         "[opnpc2,swan_seatroll_queen]", "[ai_opplayer2,swan_seatroll_queen]",
         "if (npc_range(coord) <= 1) {", "~ssq_queen_melee;", "~ssq_queen_water_wave;",
         "~ssq_queen_prayer_drain;", "[proc,ssq_queen_overhead_prayer]()(boolean)",
         "~playerhit_n_melee(^crush_style, randominc(^ssq_queen_melee_maxhit));",
         "~npc_generic_magicattack;", "npc_anim(swan_queen_spellcast, 0);",
         "stat_sub(prayer, min(^ssq_queen_prayer_drain, stat(prayer)), 0);",
         "[ai_queue3,swan_seatroll_queen]", "%varbit_swansong = ^ssq_queen_dead;",
         "[debugproc,swansong_queen_hp]", "[debugproc,swansong_troll_hp]"),
        "Swan Song Sea Troll Queen",
    )
    require("swan_seatroll_queen, 100);" not in finale,
            "Swan Song: the Queen is added for 100 ticks again (a despawn soft-locks stage 170)")


def check_troubledtortugans() -> None:
    """Troubled Tortugans' two gryphons are real fights (with no block both would
    fight on npc_default.npc's 10 hp). Wiki Gryphon_(Troubled_Tortugans) oldid
    15200682, Shellbane_gryphon_(Troubled_Tortugans) oldid 15267129; the cache
    stat1..6 agree."""
    npc = _config(TT_NPC)
    gryphon = _npc_block(npc, "tt_conch_gryphon")
    for line in ("hitpoints=110", "attack=65", "strength=75", "defence=50", "magic=50",
                 "huntmode=aggressive", "param=attackrate,5", "param=damagetype,^crush_style",
                 "param=crushdefence,40", "param=magicdefence,100", "param=death_drop,null"):
        require(line in gryphon, f"Troubled Tortugans: [tt_conch_gryphon] lacks `{line}`")
    boss = _npc_block(npc, "tt_pearl_gryphon")
    for line in ("hitpoints=400", "attack=160", "strength=210", "defence=120", "ranged=150",
                 "magic=100", "huntmode=aggressive", "param=attackrate,5", "param=rangeattack,20",
                 "param=crushdefence,40", "param=magicdefence,100", "param=death_drop,null"):
        require(line in boss, f"Troubled Tortugans: [tt_pearl_gryphon] lacks `{line}`")
    fights = TT_FIGHTS.read_text()
    require_text(
        fights,
        ("[opnpc2,tt_conch_gryphon]", "[opnpc2,tt_pearl_gryphon]", "@player_combat_start;",
         "[ai_opplayer2,tt_conch_gryphon]", "[ai_opplayer2,tt_pearl_gryphon]",
         "[ai_queue3,tt_conch_gryphon]", "[ai_queue3,tt_pearl_gryphon]",
         "npc_add(^ttq_cave_gryphon_coord, tt_conch_gryphon, ^ttq_fight_duration);",
         "npc_add(^ttq_pearl_gryphon_coord, tt_pearl_gryphon, ^ttq_fight_duration);",
         "%varbit_tt = ^ttq_elder3;", "%varbit_tt = ^ttq_korel2;",
         "~playerhit_n_melee_bypass_prayer", "~npc_default_death;"),
        "Troubled Tortugans gryphon fights",
    )
    require_text(TT_CORE.read_text(),
                 ("[oploc1,tt_lair_entrance]", "~ttq_spawn_cave_gryphon;", "[label,ttq_mooring_disembark]",
                  "~ttq_spawn_pearl;"),
                 "Troubled Tortugans fight entry points")


def check_twilightspromise() -> None:
    """Twilight's Promise: Mezan and the eight Teomat cultists are real fights (with
    no block they fought on npc_default.npc's 10 hp and died in a tick). Wiki
    Knight_of_Varlamore_(Twilight's_Promise) oldid 15200510, Cultist oldid 15326762,
    Twilight's_Promise oldid 15356498."""
    base = ROOT / "OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_twilightspromise"
    npc = _config(base / "configs/twilightspromise.npc")
    for name, needles in (
        ("vmq2_knight_6_combat", ("hitpoints=100", "attack=70", "strength=70", "defence=40",
                                  "magic=20", "param=attackrate,5", "param=damagetype,^slash_style",
                                  "param=strengthbonus,0", "param=stabdefence,28",
                                  "param=slashdefence,26", "param=crushdefence,10",
                                  "param=magicdefence,5", "param=death_drop,null",
                                  # RSProx 4444/1679: he yields at nothing left, never dies.
                                  "param=death_script,yes")),
    ) + tuple(
        (f"vmq2_cultist_{kind}", ("hitpoints=25", "attack=30", "strength=35", "defence=30",
                                   "param=attackrate,4", "param=damagetype,^stab_style",
                                   "param=strengthbonus,0", "param=crushdefence,30",
                                   "param=death_drop,null"))
        for kind in ("m_1", "m_2", "m_3", "f_1", "f_2", "f_3")
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Twilight's Promise: [{name}] lacks `{line}`")
    colosseum = (base / "scripts/twilightspromise_colosseum.rs2").read_text()
    require_text(
        colosseum,
        # RSProx index 4444 [1401..1641] / 1679 [1649..1702]: the copy, his spawn
        # tile, the prayer counted on the landing and said a tick later, his
        # overhead on every swing, and the yield (no death) into the way out.
        ("[proc,tp_mezan_start]", "~map_instance_from_square(^tp_arena_template);",
         "npc_add(map_instance_coord($handle, 32, 36, 0), vmq2_knight_6_combat",
         "npc_setmode(opplayer2);",
         "[opnpc2,vmq2_knight_6_combat]", "~npc_retaliate(0);", "@player_combat_start;",
         "[proc,tp_mezan_prepare_hit]", "[ai_queue2,vmq2_knight_6_combat]",
         "~npc_default_damage(last_int);", "$count < ^tp_mezan_streak",
         "npc_queue(4, $code, 1);", "[ai_queue4,vmq2_knight_6_combat]",
         "npc_headicon(0, 440, calc($code - 1));", "[ai_opplayer2,vmq2_knight_6_combat]",
         "~npc_meleeattack;", "[ai_queue3,vmq2_knight_6_combat]",
         "npc_changetype(vmq2_knight_6_combat_done, 0);", "npc_setops(0);",
         "queue(tp_mezan_beaten, 1, 0);", "%varbit_vmq2_colosseum_knight = 2;"),
        "Twilight's Promise colosseum script",
    )
    funnel = (ROOT / "OSRS-Content/osrs-content/server/scripts/osrs243/skill_combat/scripts/player/player_hit_npc_prepare.rs2").read_text()
    require("~tp_mezan_prepare_hit($prepared, $style, $hit_success)" in funnel,
            "Twilight's Promise: player_hit_npc_prepare does not call ~tp_mezan_prepare_hit")
    battle = (base / "scripts/twilightspromise_battle.rs2").read_text()
    require_text(
        battle,
        # RSProx index 4444 [2252..2430]: a copy, the cast in pairs, one cultist
        # on the player, every death counted, the aftermath on the eighth.
        ("[proc,tp_battle_start]", "~cutscene_copy_enter(^tp_battle_template, 33, 43)",
         "~tp_battle_actor(32, 39, vmq2_cultist_m_1, 33, 43)",
         "npc_setmode(opplayer2);", "[opnpc2,vmq2_cultist_m_1]", "[opnpc2,vmq2_cultist_f_3]",
         "[ai_opnpc2,vmq2_guard_1]", "[ai_queue3,vmq2_cultist_m_1]", "[ai_queue3,vmq2_cultist_f_3]",
         "%varp_torirs_tp_battle_kills >= ^tp_cultists_total", "queue(tp_battle_won, 0, 0);",
         "[queue,tp_battle_won]", "%varbit_vmq2 = ^tp_finish;"),
        "Twilight's Promise battle script",
    )


def check_meatandgreet() -> None:
    """Meat and Greet's Dire Wolf Alpha, its pups and the arena Minotaur are real
    fights (with no block they fought on npc_default.npc's 10 hp and died in a
    tick, as Contact!'s scarab and Swan Song's Queen did). Wiki Dire_Wolf_Alpha
    oldid 15208071, Dire_Wolf oldid 15208070 (Meat and Greet version, id 13813),
    Minotaur_(Meat_and_Greet) oldid 15200556, Meat_and_Greet oldid 15355341."""
    npc = _config(MAG_NPC)
    for name, needles in (
        ("mag_direwolf", ("hitpoints=100", "attack=120", "strength=110", "defence=80",
                          "magic=40", "huntmode=aggressive", "forcemulti=yes",
                          "param=attackrate,4", "param=damagetype,^stab_style",
                          "param=strengthbonus,0", "param=death_drop,null")),
        ("mag_direwolf_minion", ("hitpoints=10", "attack=75", "strength=75", "defence=70",
                                 "ranged=20", "param=attackrate,4",
                                 "param=damagetype,^ranged_style", "param=rangeattack,500",
                                 "param=death_drop,null")),
        ("mag_minotaur", ("hitpoints=240", "attack=140", "strength=110", "defence=100",
                          "magic=100", "huntmode=aggressive", "param=attackrate,5",
                          "param=damagetype,^crush_style", "param=crushattack,60",
                          "param=strengthbonus,10", "param=magicattack,300",
                          "param=magic_maxhit,14", "param=stabdefence,30",
                          "param=slashdefence,20", "param=crushdefence,50",
                          "param=magicdefence,80", "param=death_drop,null")),
    ):
        block = _npc_block(npc, name)
        for line in needles:
            require(line in block, f"Meat and Greet: [{name}] lacks `{line}`")
    fights = MAG_FIGHTS.read_text()
    require_text(
        fights,
        ("[proc,mg_enter_den]", "~map_instance_from_square(^mg_den_template);",
         "npc_add(map_instance_coord($handle, ^mg_den_alpha_x, ^mg_den_alpha_z, 1), mag_direwolf",
         "[opnpc2,mag_direwolf]", "[opnpc2,mag_direwolf_minion]", "[opnpc2,mag_minotaur]",
         "[ai_opplayer2,mag_direwolf]", "~npc_meleeattack;", "npc_add(movecoord(npc_coord, random(3), 0, -1), mag_direwolf_minion",
         "[ai_opplayer2,mag_direwolf_minion]", "~npc_rangeattack;",
         "[ai_queue3,mag_direwolf]", "%varbit_mag_meat = ^mg_meat_kill;",
         "obj_add($spot, wolf_bones, 1, ^lootdrop_duration);", "npc_del;",
         "[proc,mg_enter_arena]", "~map_instance_from_square(^mg_arena_template);",
         "npc_add($spot, mag_minotaur, 12000);", "[ai_opplayer2,mag_minotaur]",
         "npc_say(\"Moo!\");", "npc_say(\"Moooooo!\");", "~npc_generic_magicattack;",
         "npc_attackdelay($rate);", "[ai_queue3,mag_minotaur]", "%varbit_mag = ^mg_lelia3;",
         "~npc_default_death;"),
        "Meat and Greet fights",
    )
    # The quest never hands the kebabs over by script alone: the stage writes are
    # dialogue and fight consequences.
    npcs = MAG_NPCS.read_text()
    require_text(npcs, ("[proc,mg_pin_dial]", "if_openmain(number_pad);",
                        "runclientscript*(torirs_numpad_build)", "p_countdialog_noprompt;",
                        "^mg_pin_code"),
                 "Meat and Greet pin pad")


def check_creature_of_fenkenstrain() -> None:
    require_text(
        FENK_CONSTANT.read_text(),
        ("^fenk_experiment_cave = 0_55_155_57_7",
         "^fenk_ed_grave = 0_56_54_24_35",
         "^fenk_mausoleum_torso_grave = 0_54_55_46_56",
         "^fenk_mausoleum_arms_grave = 0_54_55_48_57",
         "^fenk_mausoleum_legs_grave = 0_54_55_50_56"),
        "Creature of Fenkenstrain exact route constants",
    )
    core = FENK_CORE.read_text()
    require_text(
        core,
        ("Partial completion of The Restless Ghost", "%varp_prieststart < ^priest_started",
         "%varp_priestperil < ^fenk_pip_gate", "They are checked at conductor casting"),
        "Creature of Fenkenstrain requirements",
    )
    require_text(FENK_FINISH.read_text(),
                 ("stat(thieving) < ^fenk_thieve_req", "stat_advance(thieving, ^fenk_thieve_xp);"),
                 "Creature of Fenkenstrain final boostable Thieving gate")
    parts = FENK_PARTS.read_text()
    require_text(
        parts,
        ("[oploc1,fenk_coffin]", "p_teleport(^fenk_experiment_cave);",
         "[opnpc2,fenk_experiment_1]", "[apnpc2,fenk_experiment_1]",
         "[proc,fenk_can_attack_key_experiment]()(boolean)",
         "%varbit_fenk_unlocked_cavern = 1 | inv_total(inv, fenk_mausoleum_key) > 0",
         "You don't have the heart to kill the poor creature again.",
         "[ai_queue3,fenk_experiment_1]",
         "obj_add_private(npc_coord, fenk_mausoleum_key, 1, ^lootdrop_duration, 100);",
         "~npc_default_death;", "[oploc1,fenk_mausoleum_door]",
         "inv_del(inv, fenk_mausoleum_key, 1);", "%varbit_fenk_unlocked_cavern = 1;",
         "[oploc1,fenk_chest_open]", "inv_total(inv, fenk_mausoleum_key) > 0",
         "inv_freespace(inv) < 1", "You take a key out of the chest.",
         "loc_coord = ^fenk_ed_grave", "loc_coord = ^fenk_mausoleum_torso_grave",
         "loc_coord = ^fenk_mausoleum_arms_grave", "loc_coord = ^fenk_mausoleum_legs_grave"),
        "Creature of Fenkenstrain cave, key and body-part route",
    )
    require("npc_add(^fenk_experiment_cave" not in parts,
            "Creature of Fenkenstrain: memorial must not duplicate a static Experiment")
    generic_drop = FENK_EXPERIMENT_DROP.read_text()
    require_text(
        generic_drop,
        ("[ai_queue3,fenk_experiment_2]", "[ai_queue3,fenk_experiment_3]",
         "~npc_default_death;", "conditional 1/4 Experiment bone remains deferred"),
        "Creature of Fenkenstrain level-25 ordinary drops",
    )
    require("fenk_mausoleum_key" not in generic_drop and "rag_experiment_bone" not in generic_drop,
            "Creature of Fenkenstrain: level-25 Experiments must not leak quest keys or deferred bones")
    require_text(
        _config(FENK_GENERATED_COMBAT),
        ("[fenk_experiment_1]", "hitpoints=40", "attack=40", "strength=50",
         "defence=50", "magic=1", "ranged=1", "respawnrate=8",
         "param=attackrate,4", "param=damagetype,0", "param=stabattack,0",
         "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0",
         "param=magicdefence,0", "param=rangedefence,0", "param=death_drop,bones"),
        "Creature of Fenkenstrain level-51 Experiment combat row",
    )
    require_text(
        FENK_LIGHTNING.read_text(),
        ("[oploc1,fenk_shed_door]", "inv_total(inv, fenk_shed_key) < 1",
         "%varbit_fenk_unlocked_shed = 1;", "inv_add(inv, fenk_cane, 1);",
         "inv_total(inv, bronzecraftwire) < 1", "inv_del(inv, bronzecraftwire, 1);",
         "if (loc_coord ! 1_55_55_24_35)", "[proc,fenk_try_cast_conductor]()(boolean)",
         "stat(crafting) < ^fenk_craft_req", "inv_del(inv, silver_bar, 1);",
         "stat_advance(crafting, 500);"),
        "Creature of Fenkenstrain shed, brush and conductor route",
    )
    require_text(
        FENK_SMELTING.read_text(),
        ("case silver_bar :", "if (~fenk_try_cast_conductor = true)", "@craft_silver;"),
        "Creature of Fenkenstrain real-furnace integration",
    )


def check_roving_elves() -> None:
    require_text(
        ROVING_CONSTANT.read_text(),
        (
            "^rovingelves_islwyn_coord = 0_35_49_51_11",
            "^rovingelves_eluned_coord = 0_35_49_49_9",
            "^rovingelves_chalice_coord = 0_40_154_43_54",
            "^rovingelves_bow_price = 900000",
            "^rovingelves_shield_price = 750000",
            "^rovingelves_reward_charges = 500",
            "^rovingelves_full_charges = 2500",
        ),
        "Roving Elves exact route, reward and charge constants",
    )
    require_text(
        CATEGORY_PACK.read_text(),
        (
            "46=trail_clue_easy", "47=trail_clue_hard",
            "48=trail_clue_hard_challenge", "50=trail_clue_hard_puzzle",
            "51=trail_clue_medium", "52=trail_clue_medium_challenge",
            "180=trail_clue_medium_key", "750=trail_clue_elite_step",
            "959=trail_clue_master_puzzle",
        ),
        "Roving Elves tomb clue-category coverage",
    )
    waterfall = ROVING_WATERFALL_LOCS.read_text()
    require_text(
        waterfall,
        (
            "[proc,waterfall_tomb_item_forbidden]",
            "case magic_runes, firemaking_logs, arrowheads",
            "weapon_pickaxe", "trail_clue_master_puzzle",
            "case arrow_shaft, feather, headless_arrow, bow_string, knife, needle",
            "if ($obj = bh_rune_pouch | $obj = goblin_rpg)",
            "case monkrobetop, monkrobebottom",
            "[proc,waterfall_tomb_forbidden_loadout]",
            "while ($slot < inv_size(inv))", "while ($slot < inv_size(worn))",
            "[proc,waterfall_can_enter_glarials_tomb]",
            "[oplocu,glarials_tombstone_waterfall_quest]",
            "if (%varp_waterfall_quest = ^waterfall_complete | inv_total(worn, glarials_amulet_waterfall_quest) > 0 | inv_total(inv, glarials_amulet_waterfall_quest) > 0)",
            "[oploc1,baxtorian_crate_waterfall_quest]",
            "inv_add(inv, baxtorian_key_waterfall_quest, 1);",
        ),
        "Roving Elves Glarial tomb and post-Waterfall route",
    )
    generated = _config(ROVING_GENERATED_COMBAT)
    moss_row = generated.split("[roving_mossgiant]", 1)[1].split("\n[", 1)[0]
    require_text(
        moss_row,
        (
            "hitpoints=120", "attack=60", "strength=60", "defence=60",
            "magic=1", "ranged=1", "respawnrate=10", "huntmode=aggressive",
            "param=attackrate,6", "param=damagetype,2",
            "param=crushattack,66", "param=strengthbonus,62",
            "param=stabdefence,0", "param=slashdefence,0",
            "param=crushdefence,0", "param=magicdefence,0",
            "param=rangedefence,0", "param=death_drop,big_bones",
        ),
        "Roving Elves Moss Guardian combat row",
    )
    moss = ROVING_MOSS.read_text()
    require_text(
        moss,
        (
            "[opnpc2,roving_mossgiant]", "[apnpc2,roving_mossgiant]",
            "~waterfall_tomb_forbidden_loadout()",
            "[ai_opplayer2,roving_mossgiant]",
            "def_int $attack_roll = ~npc_melee_attack_roll(^crush_style);",
            "~player_defence_roll(^crush_style)",
            "~player_defence_roll(^magic_style)",
            "spotanim_pl(roving_mossgiant_impact, 92, 0);",
            "~playerhit_n_melee_bypass_prayer(^magic_style",
            "npc_attackdelay(6);", "[ai_queue3,roving_mossgiant]",
            "npc_findhero", "p_finduid(uid)",
            "obj_add_private(npc_coord, roving_old_consecration_seed, 1",
            "%varp_torirs_rovingelves_quest = ^rovingelves_obtained_old_seed;",
            "if (random(400) = 0)", "dorgesh_construction_bone",
            "if (random(10025) < 2)", "dorgesh_construction_bone_curved",
            "~npc_default_death;",
        ),
        "Roving Elves credited Guardian combat and loot",
    )
    require("@wiki_moss_giant_drop" not in moss and "@moss_giant_drop" not in moss,
            "Roving Elves: Moss Guardian must not use a generic moss-giant table")
    eluned = ROVING_ELUNED.read_text()
    require_text(
        eluned,
        (
            "[proc,rovingelves_eluned_login]", "%varbit_roving_female_woodelf = 2;",
            "[opnpc1,roving_female_woodelf]", "[opnpc1,eluned_prif]",
            "inv_del(inv, roving_old_consecration_seed, 1);",
            "inv_add(inv, roving_new_consecration_seed, 1);",
            "if (inv_total(inv, roving_new_consecration_seed) = 0)",
            "if (inv_freespace(inv) < 1)",
        ),
        "Roving Elves Eluned transform, enchantment and recovery",
    )
    require_text(
        ROVING_SEED.read_text(),
        (
            "[opheld1,roving_new_consecration_seed]",
            "if (inv_total(inv, spade) < 1)",
            "inzone(^rovingelves_chalice_zone_min, ^rovingelves_chalice_zone_max, coord)",
            "loc_find(^rovingelves_chalice_coord, baxtorian_chalice_waterfall_quest)",
            "inv_del(inv, roving_new_consecration_seed, 1);",
            "%varp_torirs_rovingelves_quest = ^rovingelves_seed_planted;",
            "loc_add(^rovingelves_chalice_coord, roving_crystal_growth, 0, centrepiece_straight, 20);",
        ),
        "Roving Elves spade, Chalice and growth ritual",
    )
    islwyn = ROVING_ISLWYN.read_text()
    require_text(
        islwyn,
        (
            "[proc,rovingelves_islwyn_login]", "%varbit_roving_bowyer = 2;",
            "if (%varp_regicide_quest ! ^regicide_complete | %varp_waterfall_quest ! ^waterfall_complete)",
            "~p_choice3(\"Shields are for wimps! Give me the bow!\"",
            "inv_add(inv, crystal_bow, 1);",
            "inv_add(inv, crystal_shield, 1);",
            "~crystal_set_charges(inv, crystal_bow, ^rovingelves_reward_charges);",
            "~crystal_set_charges(inv, crystal_shield, ^rovingelves_reward_charges);",
            "[opnpc3,roving_bowyer]", "[opnpc3,roving_islwyn_2ops]",
            "def_int $price = ^rovingelves_bow_price;",
            "$price = ^rovingelves_shield_price;",
            "~crystal_set_charges(inv, $item, ^rovingelves_full_charges);",
        ),
        "Roving Elves crystal reward and fixed-price purchases",
    )
    require("npc_add(" not in islwyn and "npc_add(" not in eluned,
            "Roving Elves: cache-authored camp NPCs must not be duplicated")
    require_text(
        ROVING_LEVEL_REQUIRE.read_text(),
        (
            "case crystal_bow, crystal_bow_2500, crystal_shield, crystal_shield_2500",
            "roving_crystal_bow_new", "roving_crystal_shield_new",
            "if (%varp_torirs_rovingelves_quest < ^rovingelves_complete)",
        ),
        "Roving Elves crystal equipment completion gate",
    )


def check_ghosts_ahoy() -> None:
    """Ghosts Ahoy as RSProx index 4462 (rev 241, 2026-11-02) recorded it:
    docs/rsprox-analysis/quests/ghosts_ahoy.md."""
    require_text(
        AHOY_CONSTANT.read_text(),
        (
            "^ahoy_req_agility = 25", "^ahoy_req_cooking = 20",
            "^ahoy_reward_prayer_xp = 24000", "^ahoy_barrier_toll = 2",
            "^ahoy_boat_fare = 25", "^ahoy_runedraw_stake = 25",
            # Jagex's stage values, each written on its recorded tick.
            "^ahoy_talked_velorina = 1", "^ahoy_talked_necrovarus = 2",
            "^ahoy_told_of_crone = 3", "^ahoy_gathering_items = 4",
            "^ahoy_need_amulet = 5", "^ahoy_amulet_enchanted = 6",
            "^ahoy_necrovarus_defeated = 7", "^ahoy_complete = 8",
            "^ahoy_petition_burnt = 31",
            "^ahoy_captain_chest_coord = 1_56_55_35_25",
            # The lower deck's chest holds the lobster and scrap 2, the rock's scrap 3.
            "^ahoy_lobster_chest_coord = 0_56_55_34_22",
            "^ahoy_rock_chest_coord = 0_56_55_22_44",
            "^ahoy_dig_book_coord = 0_59_55_27_10",
            "^ahoy_dragontooth_dock_coord = 0_59_55_16_39",
            "^ahoy_phas_dock_coord = 0_57_54_54_31",
        ),
        "Ghosts Ahoy recorded stages, tiles and fares",
    )
    require_text(
        _config(AHOY_VARP),
        (
            "[varp_torirs_ahoy_lobster_active]", "scope=temp",
            "[varp_torirs_ahoy_flag_top]", "[varp_torirs_ahoy_flag_bottom]", "[varp_torirs_ahoy_flag_skull]",
            "[varp_torirs_ahoy_ship_top]", "[varp_torirs_ahoy_ship_bottom]", "[varp_torirs_ahoy_ship_skull]",
            "[varp_torirs_ahoy_dragontooth_pass]",
        ),
        "Ghosts Ahoy private persistent puzzle state",
    )
    require_text(
        _config(AHOY_NPC),
        (
            "[giant_lobster]", "hitpoints=32", "attack=18", "strength=26",
            "defence=40", "magic=1", "ranged=1", "huntmode=aggressive",
            "param=attackrate,4", "param=damagetype,^stab_style",
            "param=stabattack,0", "param=strengthbonus,0",
            "param=stabdefence,5", "param=slashdefence,15",
            "param=crushdefence,5", "param=magicdefence,0",
            "param=rangedefence,5", "param=death_drop,null",
        ),
        "Ghosts Ahoy exact Giant Lobster combat row",
    )
    require_text(
        AHOY_HUB.read_text(),
        (
            # The barrier [1018..1054], [341..343].
            "inv_del(inv, ectotoken, ^ahoy_barrier_toll);",
            "You pay the 2 ectoken toll to enter Port Phasmatys.",
            "You don't have enough tokens to pay the toll.",
            # The petition burnt and the bone key [5949..5956].
            "inv_add(inv, ashes, 1);", "The petition form turns to ashes in your hand.",
            "obj_add_private(coord, ahoy_bone_key, 1",
            "%varbit_ahoy_questvar = ^ahoy_necrovarus_defeated;",
            # Nettles [1319..1337]: gloves or the sting, the patch gone 13 ticks.
            "inv_getobj(worn, ^wearpos_hands) = null", "You have been stung by the nettles!",
            "damage(uid, hitsplat_poison, 2);", "loc_del(13);",
            "[proc,ahoy_boil_nettle_tea]", "if (stat(cooking) < ^ahoy_req_cooking)",
            "You boil the water and make nettle tea.", "You accidentally let the water boil over.",
        ),
        "Ghosts Ahoy barrier, Necrovarus and nettle tea",
    )
    require_text(
        AHOY_CRONE.read_text(),
        ("npc_anim(human_dancing, 0);", "%varbit_ahoy_questvar = ^ahoy_amulet_enchanted;",
         "inv_setslot(worn, ^wearpos_front, amulet_of_ghostspeak_enchanted, 1);"),
        "Ghosts Ahoy crone's ritual",
    )
    book = AHOY_BOOK.read_text()
    require_text(
        book,
        (
            "[proc,ahoy_flag_init]", "calc(1 + random(6))",
            "[proc,ahoy_dye_colour](obj $dye)(int)",
            "[oploc1,ahoy_mast]", "[softtimer,ahoy_wind]", "%varbit_ahoy_windspeed",
            "The wind is blowing too hard to make out any details.",
            # The chests: the captain's takes the key and flashes, the others open.
            "if (loc_coord ! ^ahoy_captain_chest_coord",
            "loc_change(ahoy_chest_locked_active, 1);", "sound_synth(62, 1, 0);",
            "anim(human_openchest, 0);", "sound_synth(52, 1, 0);",
            "if (loc_coord = ^ahoy_lobster_chest_coord)",
            "~ahoy_give(ahoy_map_scrap_2);",
            "if (~ahoy_plane0(loc_coord) = ^ahoy_rock_chest_coord",
            "~ahoy_give(ahoy_map_scrap_3);",
            # The rocks [5296..5354].
            "anim(human_jump_stones, 26);", "sound_synth(2461, 1, 0);",
            "anim(human_falling_end, 0);", "stat_advance(agility, 100);",
        ),
        "Ghosts Ahoy per-player flag, wind, three chests and rocks",
    )
    require_text(
        book,
        (
            # [4774..4822]
            "You are attacked by a giant lobster!!",
            "npc_add(movecoord(^ahoy_lobster_chest_coord, -2, 0, 1), giant_lobster, 200);",
            "npc_setowner;", "hint_npc;", "npc_setmode(opplayer2);",
            "[opnpc2,giant_lobster]", "[apnpc2,giant_lobster]",
            "[ai_queue3,giant_lobster]", "npc_findhero", "p_finduid(uid)",
            "%varbit_ahoy_killed_lobster = 1;", "~ahoy_cleanup_lobster;",
            "[proc,ahoy_on_death]", "[proc,ahoy_on_logout]",
        ),
        "Ghosts Ahoy owner-private lobster",
    )
    # The lobster is a melee monster (wiki Giant_lobster_(Ghosts_Ahoy) oldid 15272821:
    # Stab, speed 4, max hit 4): it retaliates through the default [ai_queue1,_]
    # opplayer2 rung. An applayer2 override with no [ai_applayer2] handler made it
    # hit once and never again (seam ghostsahoy_giant_lobster_never_swings, b56).
    require("[ai_queue1,giant_lobster]" not in book and "[ai_spawn,giant_lobster]" not in book
            and "npc_setmode(applayer2);" not in book,
            "Ghosts Ahoy: the giant lobster must not be put in the ranged applayer2 mode")
    # The Kendal is a melee monster (wiki The_Kendal oldid 15199460: crush, max hit
    # 9): spawned in opplayer2 and retaliating through the default [ai_queue1,_].
    # The applayer2 overrides with no [ai_applayer2] handler kept it from ever
    # swinging (seam applayer2_npcs_that_never_swing, b56).
    kendal = MDQ_KENDAL.read_text()
    require_text(
        kendal,
        ("npc_add(^mdq_kendal_coord, mdaughter_bearman_fighter, ^mdq_kendal_lifetime);",
         "npc_setowner;", "npc_setmode(opplayer2);"),
        "Mountain Daughter private Kendal spawn",
    )
    require("[ai_queue1,mdaughter_bearman_fighter]" not in kendal
            and "[ai_spawn,mdaughter_bearman_fighter]" not in kendal
            and "npc_setmode(applayer2);" not in kendal,
            "Mountain Daughter: the Kendal must not be put in the ranged applayer2 mode")
    require("@wiki_lobster_drop" not in book and "@lobster_drop" not in book,
            "Ghosts Ahoy: quest lobster must not leak a generic lobster table")
    require_text(
        book,
        (
            "inv_add(inv, ahoy_map_complete, 1);",
            # The captain [5514..5669]: 25 tokens, the fade, the move four ticks on.
            "inv_del(inv, ectotoken, ^ahoy_boat_fare);",
            "After a long boat trip you arrive at Dragontooth Island.",
            "distance(coord, ^ahoy_dragontooth_dock_coord) <= 24",
            "[label,ahoy_captain_sail](coord $to, string $text)",
            # The dig [5629].
            "if (coord ! ^ahoy_dig_book_coord", "anim(human_dig, 0);", "sound_synth(1470, 1, 0);",
            "~ahoy_give(ahoy_book_of_haricanto);",
        ),
        "Ghosts Ahoy map, captain and exact dig",
    )
    require_text(
        AHOY_MANUAL.read_text(),
        ("[proc,ahoy_runedraw_open]", "if_openmain(ahoy_runedraw);",
         "[if_button,ahoy_runedraw:runedraw_btn_draw]",
         "[if_button,ahoy_runedraw:runedraw_btn_hold]", "Thinking...", "Your turn"),
        "Ghosts Ahoy Runedraw on interface 9",
    )
    require_text(
        AHOY_ROBES.read_text(),
        ("%varbit_ahoy_signaturecounter = ^ahoy_petition_given;",
         "[oploc1,ahoy_coffin_open]", "~ahoy_give(ahoy_robes_of_necrovarus);"),
        "Ghosts Ahoy petition and robes",
    )
    require_text(
        AHOY_SHARED.read_text(),
        ("[proc,ahoy_quest_complete]", "~ahoy_give(ectophial);",
         "stat_advance(prayer, ^ahoy_reward_prayer_xp);", "[proc,ahoy_journal]",
         "[proc,ahoy_reset]", "%varp_torirs_ahoy_lobster_active = 0;",
         "%varp_torirs_ahoy_flag_top = 0;", "%varp_torirs_ahoy_dragontooth_pass = 0;"),
        "Ghosts Ahoy completion, journal and deterministic reset",
    )
    require_text(AHOY_COOKING.read_text(), ("if (last_useitem = bowl_nettlewater)", "~ahoy_boil_nettle_tea;"),
                 "Ghosts Ahoy shared cooking-fire integration")
    require(AHOY_DYES.read_text().count("case ahoy_toy_boat_repaired :") == 6,
            "Ghosts Ahoy: all six dye triggers must reach the repaired ship")
    require_text(PLAYER_DEATH.read_text(), ("~ahoy_on_death;",),
                 "Ghosts Ahoy death cleanup")
    require_text(PLAYER_LOGOUT.read_text(), ("~ahoy_on_logout;",),
                 "Ghosts Ahoy logout cleanup")


def check_one_small_favour() -> None:
    require_text(
        OSF_CONSTANT.read_text(),
        (
            "^osf_slagilith_fight = 145",
            "^osf_slagilith_defeated = 150",
            "^osf_petra_freed = 152",
            "^osf_gang_dwarf_1_bit = 0",
            "^osf_gang_dwarf_2_bit = 1",
            "^osf_gang_dwarf_3_bit = 2",
            "^osf_gang_complete_mask = 7",
            "^osf_slagilith_lifetime = 500",
            "^osf_slagilith_coord = 0_40_153_57_45",
        ),
        "One Small Favour exact encounter constants",
    )
    require_text(
        _config(OSF_VARP),
        ("[varp_torirs_osf_gang_kills]", "[varp_torirs_osf_slagilith_active]", "scope=temp"),
        "One Small Favour owner and dwarf state",
    )
    require(_config(OSF_VARP).count("scope=temp") == 2,
            "One Small Favour: both encounter latches must reset on logout")
    require_text(
        _config(OSF_NPC),
        (
            "[slagilith]", "hitpoints=60", "attack=60", "strength=120",
            "defence=75", "magic=1", "ranged=1",
            "huntmode=aggressive_melee", "param=attackrate,6",
            "param=damagetype,2", "param=crushattack,10",
            "param=strengthbonus,0", "param=stabdefence,50",
            "param=slashdefence,50", "param=crushdefence,5",
            "param=magicdefence,5", "param=rangedefence,50",
            "param=combat_xp_multiplier,4000", "param=death_drop,null",
        ),
        "One Small Favour exact Slagilith combat row",
    )
    puzzles = OSF_PUZZLES.read_text()
    require_text(
        puzzles,
        (
            "[oplocu,favour_lady_in_wall]",
            "if (last_useitem ! favour_animate_rock)",
            "%varp_onesmallfavour = ^osf_slagilith_fight;",
            "~osf_spawn_slagilith;",
            "if (%varp_torirs_osf_slagilith_active = 1)",
            "if (%varp_onesmallfavour = ^osf_slagilith_defeated)",
            "npc_add(^osf_slagilith_coord, favour_petra, ^osf_petra_lifetime);",
            "npc_setowner;",
            "%varp_onesmallfavour = ^osf_petra_freed;",
        ),
        "One Small Favour retained-scroll cast, retry and Petra release",
    )
    require("inv_del(inv, favour_animate_rock" not in puzzles,
            "One Small Favour: animate-rock scroll must survive both casts")
    relay = OSF_RELAY.read_text()
    require_text(
        relay,
        (
            "%varp_torirs_osf_gang_kills = 0;",
            "[opnpc2,favour_gangster_dwarf]",
            "[opnpc2,favour_gangster_dwarf_2]",
            "[opnpc2,favour_gangster_dwarf_3]",
            "[apnpc2,favour_gangster_dwarf]",
            "[apnpc2,favour_gangster_dwarf_2]",
            "[apnpc2,favour_gangster_dwarf_3]",
            "[proc,osf_record_gang_kill](int $bit)",
            "%varp_torirs_osf_gang_kills = setbit(%varp_torirs_osf_gang_kills, $bit);",
            "if (%varp_torirs_osf_gang_kills = ^osf_gang_complete_mask)",
            "~osf_record_gang_kill(^osf_gang_dwarf_1_bit);",
            "~osf_record_gang_kill(^osf_gang_dwarf_2_bit);",
            "~osf_record_gang_kill(^osf_gang_dwarf_3_bit);",
            "%varp_onesmallfavour = ^osf_hammerspike_done;",
        ),
        "One Small Favour distinct all-three dwarf credit",
    )
    require_text(
        OSF_DWARF_SPAWN.read_text(),
        ("favour_gangster_dwarf", "favour_gangster_dwarf_2",
         "favour_gangster_dwarf_3"),
        "One Small Favour cache-authored dwarf gang spawns",
    )
    generated = _config(OSF_GENERATED_NPC)
    for npc, row in (
        ("favour_gangster_dwarf", ("hitpoints=40", "attack=40", "strength=40", "defence=35")),
        ("favour_gangster_dwarf_2", ("hitpoints=25", "attack=80", "strength=30", "defence=25")),
        ("favour_gangster_dwarf_3", ("hitpoints=25", "attack=30", "strength=60", "defence=57")),
    ):
        start = generated.index(f"[{npc}]")
        block = generated[start:generated.find("\n[", start + 1)]
        require_text(block, row + ("param=attackrate,5", "param=death_drop,bones"),
                     f"One Small Favour {npc} exact row")
    require_text(
        relay,
        (
            "npc_add(^osf_slagilith_coord, slagilith, ^osf_slagilith_lifetime);",
            "npc_setowner;", "npc_setmode(opplayer2);", "hint_npc;",
            "[opnpc2,slagilith]", "[apnpc2,slagilith]",
            "[ai_queue3,slagilith]", "npc_findhero", "p_finduid(uid)",
            "%varp_onesmallfavour = ^osf_slagilith_defeated;",
            "obj_add_private($drop, adamantite_ore, 1",
            "obj_add_private($drop, uncut_ruby, 1",
            "obj_add_private($drop, uncut_diamond, 1",
            "[timer,osf_slagilith_monitor]", "~osf_cleanup_slagilith;",
            "[proc,osf_on_death]", "[proc,osf_on_logout]",
            "[proc,osf_slagilith_prepare_hit]",
            "oc_category(inv_getobj(worn, ^wearpos_rhand)) = weapon_pickaxe",
            "return(divide($rolled_damage, 3));",
        ),
        "One Small Favour private Slagilith lifecycle, weakness and loot",
    )
    # The Slagilith is a melee monster (wiki Slagilith oldid 15258101: crush, max
    # hit 13): it retaliates through the default [ai_queue1,_] opplayer2 rung. An
    # applayer2 override with no [ai_applayer2] handler kept it from ever swinging
    # (seam applayer2_npcs_that_never_swing, b56).
    require("[ai_queue1,slagilith]" not in relay and "[ai_spawn,slagilith]" not in relay
            and "npc_setmode(applayer2);" not in relay,
            "One Small Favour: the Slagilith must not be put in the ranged applayer2 mode")
    require_text(
        PLAYER_HIT_FUNNEL.read_text(),
        (
            "def_boolean $slagilith = false;",
            "$slagilith_xp_damage = $prepared;",
            "$prepared = ~osf_slagilith_prepare_hit($prepared, $hit_success);",
            "$xp_damage = min($slagilith_xp_damage, npc_stat(hitpoints));",
        ),
        "One Small Favour shared pre-reduction XP funnel",
    )
    require_text(PLAYER_DEATH.read_text(), ("~osf_on_death;",),
                 "One Small Favour death cleanup")
    require_text(PLAYER_LOGOUT.read_text(), ("~osf_on_logout;",),
                 "One Small Favour logout cleanup")

# ---------------------------------------------------------------------------
# Repo-wide sweeps (seam20, 2026-09-27).
#
# Everything above checks named encounters, so a quest nobody had written a
# check for yet could not fail it: parity2b found the giant lobster, The
# Kendal, Slagilith and the Hammerspike gang by driving them, and the Giant Sea
# Snake was still sitting there. These two sweeps walk the whole pack instead.
# ---------------------------------------------------------------------------

SCRIPT_HEADER = re.compile(r"^\[([a-z0-9_]+),([^\]]+)\]")
SCRIPT_CALL = re.compile(r"([~@])([a-z0-9_]+)")

# Reaching any of these IS the player's half of an attack. The first two are
# the wildcard's own jumps (LostCity player_combat.rs2:1-2); the other three
# are the style entry points [label,player_combat_start] dispatches to, which
# LostCity's lathastrainingogre binding (combat_training_camp.rs2) calls
# directly. They are terminals: the sweep does not descend into them, since
# they call ~npc_retaliate themselves on every hit.
COMBAT_START_TERMINALS = frozenset((
    "player_combat_start", "player_combat_start_ap",
    "player_melee_attack", "player_ranged_attack", "player_magic_attack",
))

# A binding that retaliates without starting the fight ON PURPOSE, each with the
# reason. Nothing else may: the default for an Attack binding is to attack.
COMBAT_START_EXEMPT = {
    # Another Slice of H.A.M.: Sigmund's protection prayer turns every style
    # away (the label switches his prayer and says so) until the ancient mace
    # special changes him to slice_sigmund_noprayer, whose binding attacks.
    ("opnpc2", "slice_sigmund_showdown"): "prayer blocks every style until the mace special",
    ("opnpc2", "slice_sigmund_melee"): "prayer blocks every style until the mace special",
    ("opnpc2", "slice_sigmund_ranged"): "prayer blocks every style until the mace special",
    ("opnpc2", "slice_sigmund_magic"): "prayer blocks every style until the mace special",
    # ... and their AP halves (seam21), or a bow or staff skips the prayer.
    ("apnpc2", "slice_sigmund_showdown"): "prayer blocks every style until the mace special",
    ("apnpc2", "slice_sigmund_melee"): "prayer blocks every style until the mace special",
    ("apnpc2", "slice_sigmund_ranged"): "prayer blocks every style until the mace special",
    ("apnpc2", "slice_sigmund_magic"): "prayer blocks every style until the mace special",
}


def _strip_comment(line: str) -> str:
    return line.split("//", 1)[0]


def load_script_blocks() -> dict[tuple[str, str], list[tuple[str, int, str]]]:
    """Every `[trigger,name]` script in the pack's source, keyed by both halves."""
    blocks: dict[tuple[str, str], list[tuple[str, int, str]]] = {}
    for path in sorted(CONTENT.rglob("*.rs2")):
        relative = path.relative_to(CONTENT)
        if relative.parts and relative.parts[0].startswith("build"):
            continue
        current: list | None = None
        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            match = SCRIPT_HEADER.match(line)
            if match:
                name = match.group(2).split("(", 1)[0]
                current = [str(relative), number, [_strip_comment(line[match.end():])]]
                blocks.setdefault((match.group(1), name), []).append(current)
            elif current is not None:
                current[2].append(_strip_comment(line))
    return {key: [(f, n, "\n".join(body)) for f, n, body in value]
            for key, value in blocks.items()}


def opnpc2_combat_start_sweep() -> tuple[list[tuple], list[tuple], int]:
    """(misses, exempt, handler count) over every name-specific op/apnpc2."""
    blocks = load_script_blocks()
    memo: dict[tuple[str, str], tuple[bool, bool]] = {}

    def reach(kind: str, name: str, stack: frozenset) -> tuple[bool, bool]:
        # (reaches a combat-start terminal, reaches ~npc_retaliate)
        if name in COMBAT_START_TERMINALS:
            return True, False
        if kind == "~" and name == "npc_retaliate":
            return False, True
        key = (kind, name)
        if key in memo:
            return memo[key]
        if key in stack:
            return False, False
        trigger = "proc" if kind == "~" else "label"
        result = (False, False)
        for _, _, body in blocks.get((trigger, name), []):
            got = scan(body, stack | {key})
            result = (result[0] or got[0], result[1] or got[1])
        memo[key] = result
        return result

    def scan(text: str, stack: frozenset) -> tuple[bool, bool]:
        starts = retaliates = False
        for kind, name in SCRIPT_CALL.findall(text):
            got = reach(kind, name, stack)
            starts |= got[0]
            retaliates |= got[1]
        return starts, retaliates

    misses = []
    exempt = []
    count = 0
    for (trigger, name), found in sorted(blocks.items()):
        if trigger not in ("opnpc2", "apnpc2") or name == "_":
            continue
        for path, line, body in found:
            count += 1
            starts, retaliates = scan(body, frozenset())
            # A binding that hands the Attack back with `p_opnpc(2)` re-queues
            # ITSELF (the same [opnpc2,<npc>] fires again) unless it changed
            # what the npc is first (`npc_changetype`: Sire's sleeping ->
            # awake, which the new type's own binding then serves). Seam pass
            # 30: the three battle mages ended both halves in `p_opnpc(2)`, no
            # swing ever landed ('hp no bar -> no bar'), and this sweep passed
            # them because they never call ~npc_retaliate either.
            reenters = (re.search(r"\bp_opnpc\(\s*2\s*\)", body) is not None
                        and "npc_changetype" not in body)
            if (retaliates or reenters) and not starts:
                row = (trigger, name, path, line)
                if (trigger, name) in COMBAT_START_EXEMPT:
                    exempt.append(row + (COMBAT_START_EXEMPT[(trigger, name)],))
                else:
                    misses.append(row)
    return misses, exempt, count


def check_opnpc2_combat_start() -> None:
    """QUEST_AUTHORING.md trap 31, over the whole pack.

    A name-specific `[opnpc2,<npc>]`/`[apnpc2,<npc>]` replaces the wildcard
    `[opnpc2,_] @player_combat_start;` / `[apnpc2,_] @player_combat_start_ap;`
    (skill_combat/combat.rs2; LostCity player_combat.rs2:1-2) entirely. A
    binding that reaches `~npc_retaliate` (the NPC's half: fight back) but no
    combat start (the PLAYER's half) is an Attack that never swings -- no
    hitsplat, no health bar, a boss nobody can kill. Every LostCity binding
    that attacks ends in the jump (grandtree_black_demon.rs2, irvig_senay.rs2,
    tut_giant_rat.rs2).
    """
    misses, _, _ = opnpc2_combat_start_sweep()
    require(not misses,
            "trap 31: [op/apnpc2] bindings reach ~npc_retaliate but never "
            "@player_combat_start/_ap (add the jump, or an exemption with its "
            "reason):\n  " + "\n  ".join(f"[{t},{n}] {p}:{l}" for t, n, p, l in misses))


# ---------------------------------------------------------------------------
# The AP twin (seam21, 2026-09-27).
#
# `[apnpc2,_] @player_combat_start_ap;` (skill_combat/combat.rs2; LostCity
# player_combat.rs2:2) claims every Attack made from range: a bow, a staff or a
# reach weapon fires from `apRange` tiles away and the `[opnpc2,<npc>]` binding
# never runs. So an op binding that REFUSES -- "Doomion is no longer hostile
# towards you", "Deal with my guards first!", Sigmund's protection prayer -- is
# only a melee gate unless the npc has its own `[apnpc2,<npc>]` carrying the
# same gate. LostCity pairs every gated attack binding that way:
# grandtree_black_demon.rs2:1-13, game_trail/hard/zamorak_wizard.rs2:1-13 (the
# same `if` in both, then @player_combat_start / @player_combat_start_ap) and
# druidspirit/ghast.rs2:47-60. A melee weapon never takes the AP path (its
# `weapon_attackrange` is 0, so player_combat_start_ap hands it to the op), so
# a gate that only refuses melee is not bypassed -- those are the exemptions.
# ---------------------------------------------------------------------------

SCRIPT_IF = re.compile(r"\bif\s*\((.*?)\)\s*\{", re.S)

# Gated op bindings whose AP half is the wildcard ON PURPOSE, each with its reason.
APNPC2_TWIN_EXEMPT = {
    "lathastrainingogre": "melee-only refusal; ranged is the path the gate lets "
                          "through, and LostCity combat_training_camp.rs2:62 has "
                          "no [apnpc2] twin either",
    "monkey": "melee-only refusal (Tai Bwo Wannai Trio: 'Adjacent melee attacks "
              "are dodged ... ranged, Magic, and reach weapons can kill one', "
              "tbwt_monkey.rs2:1-3); the wildcard AP half is the intended kill",
    "tfa_guardian": "melee-only refusal (the flying Archive Guardian: 'It's "
                    "flying too high to hit using melee.', RSProx 4297 3/3); "
                    "ranged and magic from range are the fight, through the "
                    "wildcard AP half (tfa_guardian.rs2)",
}


def _label_closure(blocks, text: str) -> str:
    """`text` plus the body of every @label it reaches (not procs: a proc's
    `return` is its own), stopping at the combat-start terminals."""
    parts = [text]
    seen: set[str] = set()
    pending = [text]
    while pending:
        for kind, name in SCRIPT_CALL.findall(pending.pop()):
            if kind != "@" or name in seen or name in COMBAT_START_TERMINALS:
                continue
            seen.add(name)
            for _, _, body in blocks.get(("label", name), []):
                parts.append(body)
                pending.append(body)
    return "\n".join(parts)


def _gate_conditions(text: str) -> list[str]:
    return [" ".join(cond.split()) for cond in SCRIPT_IF.findall(text)]


def apnpc2_twin_sweep() -> tuple[list[tuple], list[tuple], int]:
    """(misses, exempt, gated count): every GATED name-specific [opnpc2,X] --
    an attack binding (it reaches a combat start or ~npc_retaliate) that can
    refuse (a `return` in it or a label it jumps to, or no combat start at all)
    -- needs an [apnpc2,X] whose own text (labels followed) carries every one
    of its `if (...)` conditions."""
    blocks = load_script_blocks()
    memo: dict[tuple[str, str], tuple[bool, bool]] = {}

    def reach(kind: str, name: str, stack: frozenset) -> tuple[bool, bool]:
        if name in COMBAT_START_TERMINALS:
            return True, False
        if kind == "~" and name == "npc_retaliate":
            return False, True
        key = (kind, name)
        if key in memo:
            return memo[key]
        if key in stack:
            return False, False
        trigger = "proc" if kind == "~" else "label"
        result = (False, False)
        for _, _, body in blocks.get((trigger, name), []):
            got = scan(body, stack | {key})
            result = (result[0] or got[0], result[1] or got[1])
        memo[key] = result
        return result

    def scan(text: str, stack: frozenset) -> tuple[bool, bool]:
        starts = retaliates = False
        for kind, name in SCRIPT_CALL.findall(text):
            got = reach(kind, name, stack)
            starts |= got[0]
            retaliates |= got[1]
        return starts, retaliates

    misses = []
    exempt = []
    gated = 0
    for (trigger, name), found in sorted(blocks.items()):
        if trigger != "opnpc2" or name == "_":
            continue
        for path, line, body in found:
            starts, retaliates = scan(body, frozenset())
            if not (starts or retaliates):
                continue  # op 2 is not Attack here (Bank, Talk-to, ...)
            closure = _label_closure(blocks, body)
            if starts and not re.search(r"\breturn\b", closure):
                continue  # always attacks: the wildcard AP half is the same fight
            gated += 1
            row = (name, path, line)
            if name in APNPC2_TWIN_EXEMPT:
                exempt.append(row + (APNPC2_TWIN_EXEMPT[name],))
                continue
            twins = blocks.get(("apnpc2", name))
            if not twins:
                misses.append(row + ("no [apnpc2] twin",))
                continue
            twin_text = "\n".join(_label_closure(blocks, b) for _, _, b in twins)
            twin_conditions = set(_gate_conditions(twin_text))
            lost = [c for c in _gate_conditions(closure) if c not in twin_conditions]
            if lost:
                misses.append(row + ("[apnpc2] twin lacks the gate: if (" +
                                     ") / if (".join(lost) + ")",))
    return misses, exempt, gated


def check_apnpc2_twins() -> None:
    """QUEST_AUTHORING.md trap 31, the AP half: a gated [opnpc2,X] needs a
    gated [apnpc2,X], or a ranged/magic attacker skips the gate."""
    misses, _, _ = apnpc2_twin_sweep()
    require(not misses,
            "trap 31 (AP half): gated [opnpc2] bindings a ranged or magic attack "
            "bypasses through the wildcard [apnpc2,_] (add an [apnpc2] twin with "
            "the same gate, or an APNPC2_TWIN_EXEMPT entry with its reason):\n  " +
            "\n  ".join(f"[opnpc2,{n}] {p}:{l}: {why}" for n, p, l, why in misses))


# The inventory's `varp` column names an AUXILIARY varp for these rows, not the
# one the quest's completion is written to. The replacement is the var the
# quest assigns its own `^<const_complete>` to (or, for a tier 1 row, the varp
# its test's `quest.bind` reads).
# needs: tools/quest_gate/quest_inventory.tsv -- correct these rows at source.
PROGRESS_VARP_OVERRIDES = {
    "quest_chompybird": ("varp_chompybird",),                    # was chompybird_kills
    "quest_cog": ("varp_cogquest",),                             # was cog_bits; cog.lua binds cogquest
    "quest_crest": ("varp_crestquest",),                         # was crest_spells_levers_gauntlets
    "quest_desertrescue": ("varp_desertrescue",),                # was desertrescue_map_mechanisms
    "quest_eadgar": ("varp_eadgar_quest",),                      # was eadgar_bits; eadgar.lua binds it
    "quest_elemental_workshop": ("varbit_elemental_workshop_finished",),  # elemental_workshop.lua binds it
    "quest_horror": ("varbit_horrorquest",),                       # was horror_boss_active
    "quest_onesmallfavour": ("varp_onesmallfavour",),            # was osf_gang_kills (temp by design)
    "quest_routequest": ("varp_routequest",),                    # was routequest_myreque_bits
    "quest_totem": ("varp_totemquest",),                         # was handelmort_traps_disabled
    "quest_zombiequeen": ("varp_zombiequeen",),                  # was zq_map_mechanisms
}
QUEST_INVENTORY = ROOT / "tools/quest_gate/quest_inventory.tsv"
ALL_VARP = ROOT / "OSRS-Content/osrs-content/configs/osrs243/all.varp"
ALL_VARBIT = ROOT / "OSRS-Content/osrs-content/configs/osrs243/all.varbit"


def load_content_varp_defs() -> dict[str, dict]:
    """What the server pack answers for each varp a .varp file names.

    The pack merges every block for a name key by key (cachepack's merge): an
    authored file outranks a `.generated.` one (cp_merge_rank_for), so the
    generated layer that states every varp's fields explicitly
    (server/scripts/osrs243/_explicit/) only answers for a key nothing hand-written
    states. A varp no .varp file names has no def: never transmitted, never
    saved.
    """
    keys: dict[str, dict[str, tuple[int, str, str]]] = {}

    def walk(directory: Path) -> None:
        for name in sorted(os.listdir(directory)):
            if name.startswith("."):
                continue
            path = directory / name
            if path.is_dir():
                walk(path)
            elif name.endswith(".varp"):
                rank = 1 if ".generated." in name else 2
                current = None
                for raw in config_text.read_lines(path, errors="replace"):
                    line = _strip_comment(raw).strip()
                    if not line:
                        continue
                    header = re.match(r"^\[([^\]]+)\]$", line)
                    if header:
                        current = keys.setdefault(header.group(1), {})
                        continue
                    if current is None or "=" not in line:
                        continue
                    key, value = (part.strip() for part in line.split("=", 1))
                    if key in ("transmit", "scope") and value != "default" and \
                            rank >= current.get(key, (0, "", ""))[0]:
                        current[key] = (rank, value, str(path.relative_to(CONTENT)))

    walk(CONTENT)
    defs: dict[str, dict] = {}
    for symbol, stated in keys.items():
        files = sorted({where for _, _, where in stated.values()})
        defs[symbol] = {
            "file": ", ".join(files) if files else "(no transmit/scope stated)",
            "transmit": stated.get("transmit", (0, "", ""))[1] == "yes",
            "perm": stated.get("scope", (0, "", ""))[1] == "perm",
        }
    return defs


def quest_progress_varp_sweep() -> tuple[list[tuple], int]:
    """(misses, vars checked): each quest's progress varp must transmit and persist."""
    basevar: dict[str, str] = {}
    current = None
    for raw in _config(ALL_VARBIT, errors="replace").splitlines():
        line = raw.strip()
        header = re.match(r"^\[([^\]]+)\]$", line)
        if header:
            current = header.group(1)
        elif line.startswith("basevar=") and current:
            basevar[current] = line.split("=", 1)[1].strip()
    known = set(re.findall(r"^\[([^\]]+)\]", _config(ALL_VARP, errors="replace"), re.M))
    known |= our_names("varp")
    defs = load_content_varp_defs()
    misses = []
    checked = 0
    with QUEST_INVENTORY.open() as handle:
        for row in csv.DictReader(handle, delimiter="\t"):
            quest = row["dir"]
            names = PROGRESS_VARP_OVERRIDES.get(quest) or tuple(
                re.findall(r"%([a-z0-9_]+)", row["varp"]))
            require(bool(names), f"{quest}: quest_inventory.tsv names no progress varp")
            for name in names:
                carrier = basevar.get(name, name)
                require(carrier in known,
                        f"{quest}: progress var %{name} is neither a varbit nor a varp")
                checked += 1
                found = defs.get(carrier)
                if not found or not found["transmit"] or not found["perm"]:
                    via = f" (varbit on [{carrier}])" if carrier != name else ""
                    state = ("undeclared in server/scripts/**/*.varp" if not found else
                             f"{found['file']}: transmit={'yes' if found['transmit'] else 'no'}"
                             f" scope={'perm' if found['perm'] else 'temp'}")
                    misses.append((quest, name, via, state))
    return misses, checked


def check_theeyesofglouphrie() -> None:
    """The Eyes of Glouphrie's six Evil Creatures are real one-hit fights (with
    no block they spawned on npc_default.npc's 10 hp). Wiki Evil_Creature oldid
    15349482: 1 hitpoint, 1/1/1/1/1, every bonus 0, crush, speed 4, max hit 1,
    not aggressive, Bones always. Both the multi-npc wrapper the quest spawns
    (eyeglo_fluffie_N) and its attackable leaf (eyeglo_fluffie_evil_N) carry it.

    They FIGHT BACK (seam matthew-mbp-m4-b55-seam1): the same infobox's max hit
    1 and "Attacking" sound, and the cache's eyeglo_fluffie_attack seq. Max hit
    1 is strength=1 + strengthbonus 0 through [proc,npc_melee_maxhit]; a
    `retaliate=no`, or any strength / strengthbonus that rolls above 1, is the
    regression this refuses."""
    npc = _config(EYEGLO_NPC)
    for number in range(1, 7):
        for name in (f"eyeglo_fluffie_{number}", f"eyeglo_fluffie_evil_{number}"):
            block = _npc_block(npc, name)
            for line in ("hitpoints=1", "attack=1", "strength=1", "defence=1", "magic=1",
                         "ranged=1", "param=attackrate,4", "param=damagetype,^crush_style",
                         "param=crushattack,0", "param=strengthbonus,0", "param=stabdefence,0",
                         "param=slashdefence,0", "param=crushdefence,0",
                         "param=magicdefence,0", "param=rangedefence,0",
                         "param=death_drop,bones"):
                require(line in block, f"The Eyes of Glouphrie: [{name}] lacks `{line}`")
            require("huntmode=aggressive" not in block,
                    f"The Eyes of Glouphrie: [{name}] is aggressive; the wiki says No")
            require("retaliate=no" not in block,
                    f"The Eyes of Glouphrie: [{name}] says retaliate=no; wiki Evil_Creature "
                    "oldid 15349482 gives max hit 1 and an attack sound -- they fight back")
            strengths = [line for line in block if line.startswith("strength=")]
            require(strengths == ["strength=1"],
                    f"The Eyes of Glouphrie: [{name}] strength lines {strengths}; max hit must be 1")
    anims = config_text.revision_text(_TREE, "osrs243", "npc")   # each record whole in its home
    for number in range(1, 7):
        block = _npc_block(anims, f"eyeglo_fluffie_{number}")
        require("param=attack_anim,eyeglo_fluffie_attack" in block,
                f"The Eyes of Glouphrie: [eyeglo_fluffie_{number}] lost its cache swing "
                "eyeglo_fluffie_attack (npc_anims.generated.npc)")
    quest = EYEGLO_QUEST.read_text()
    needles = []
    for number in range(1, 7):
        needles += [f"[opnpc2,eyeglo_fluffie_{number}]", f"[ai_queue3,eyeglo_fluffie_{number}]"]
    needles += ["@player_combat_start;", "~eyeglo_check_creatures_done;", "~npc_default_death;",
                "%varbit_eyeglo_quest = ^eyeglo_creatures_defeated;",
                "[proc,eyeglo_reveal_creatures]"]
    require_text(quest, tuple(needles), "The Eyes of Glouphrie kill chain")


def check_shadow_of_the_storm() -> None:
    """Shadow of the Storm's Agrith-Naar is a real fight (with no block he fought
    on the engine default's 10 hp and died after 10 damage in 9 ticks, b66
    shadowstorm run 2). Wiki Agrith_Naar oldid 15350581 (id 911, level 100);
    cache all.npc stat1..6 = 83/82/90/95/100/100 agrees."""
    manifest = json.loads(MANIFEST.read_text())
    rows = [row for row in manifest["encounters"] if row["id"] == "quest-shadow-of-the-storm"]
    require(len(rows) == 1, "manifest: expected exactly one Shadow of the Storm row")
    require(rows[0]["implementation_status"] == "implementation-in-progress",
            "Shadow of the Storm: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(rows[0][key]), f"Shadow of the Storm: empty evidence field {key}")
    require(15350581 in {audit["revision"] for audit in rows[0]["source_audits"]},
            "Shadow of the Storm: pinned Agrith_Naar Wiki audit drifted")
    block = _npc_block(_config(SHADOWSTORM_NPC), "agrith_naar")
    # hitpoints 96: fitted to RSProx 4477's 62 headbar readings (OSRS-Content
    # db72c124d6; the cache's 95 misses 8 of them).
    for line in ("hitpoints=96", "attack=83", "strength=90", "defence=82", "magic=100",
                 "ranged=100", "huntmode=aggressive", "param=attackrate,4",
                 "param=damagetype,^crush_style", "param=strengthbonus,0",
                 "param=crushattack,0", "param=crushdefence,0", "param=magicdefence,0",
                 "param=elemental_weakness,^element_water",
                 "param=elemental_weakness_percent,25", "param=death_drop,vile_ashes"):
        require(line in block, f"Shadow of the Storm: [agrith_naar] lacks `{line}`")
    require_text(SHADOWSTORM_CONSTANT.read_text(), ("^sots_agrith_fireblast_max = 10",),
                 "Shadow of the Storm Fire Blast max (wiki 10 Magic)")
    require_text(
        SHADOWSTORM_RITUAL.read_text(),
        ("[opnpc2,agrith_naar]\n@player_combat_start;", "[ai_opplayer2,agrith_naar]",
         "~npc_meleeattack;", "~sots_agrith_fireblast;", "[ai_queue3,agrith_naar]",
         # Without Silverlight in melee range the last hitpoint holds (the
         # RSProx 4477 rebuild clamps the blow instead of reviving him).
         "[ai_queue2,agrith_naar]", "$damage = sub(npc_stat(hitpoints), 1);",
         "~sots_agrith_can_slay = false", "queue(sots_agrith_slain, 0, 0);"),
        "Shadow of the Storm Agrith-Naar fight",
    )


def check_between_a_rock() -> None:
    """Between a Rock...'s Arzinian Avatar is a real fight (with no block every
    variant fought on the engine default's 10 hp and died in one hit, b58/b67
    betweenarock). Wiki Arzinian_Avatar_of_Strength/Ranging/Magic oldids
    15200005/15200004/15200003; cache all.npc stat1..6 agrees for all nine."""
    manifest = json.loads(MANIFEST.read_text())
    rows = [row for row in manifest["encounters"] if row["id"] == "quest-between-a-rock"]
    require(len(rows) == 1, "manifest: expected exactly one Between a Rock... row")
    require(rows[0]["implementation_status"] == "implementation-in-progress",
            "Between a Rock...: status drift")
    for key in ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                "trigger_handlers", "loot_contract", "test_ids", "known_gaps"):
        require(bool(rows[0][key]), f"Between a Rock...: empty evidence field {key}")
    revisions = {audit["revision"] for audit in rows[0]["source_audits"]}
    for revision in (15200005, 15200004, 15200003):
        require(revision in revisions, f"Between a Rock...: pinned Avatar Wiki audit {revision} drifted")
    text = _config(BETWEENAROCK_NPC)
    # name: (hitpoints, attack, strength, defence, ranged, magic, style, extra lines)
    avatars = {
        "dwarf_rock_avatar_warrior": (200, 150, 130, 120, 0, 0, "crush", ()),
        "dwarf_rock_avatar_warrior_green": (100, 110, 100, 95, 0, 0, "crush", ("param=rangedefence,80",)),
        "dwarf_rock_avatar_warrior_yellow": (70, 70, 65, 50, 0, 0, "crush", ("param=rangedefence,40",)),
        "dwarf_rock_avatar_archer": (200, 20, 110, 130, 140, 0, "ranged", ("param=rangebonus_ammo,19",)),
        "dwarf_rock_avatar_archer_green": (100, 10, 100, 120, 110, 0, "ranged",
                                           ("param=rangebonus_ammo,10", "param=rangedefence,20")),
        "dwarf_rock_avatar_archer_yellow": (70, 10, 40, 75, 75, 0, "ranged",
                                            ("param=rangebonus_ammo,5", "param=rangedefence,15")),
        "dwarf_rock_avatar_mage": (200, 10, 100, 130, 0, 150, "magic", ("param=magic_maxhit,15",)),
        "dwarf_rock_avatar_mage_green": (100, 10, 90, 120, 0, 120, "magic",
                                         ("param=magic_maxhit,13", "param=rangedefence,15")),
        "dwarf_rock_avatar_mage_yellow": (70, 10, 50, 75, 0, 75, "magic",
                                          ("param=magic_maxhit,8", "param=rangedefence,10")),
    }
    for name, (hp, att, strength, defence, ranged, magic, style, extra) in avatars.items():
        block = _npc_block(text, name)
        require(bool(block), f"Between a Rock...: no [{name}] block")
        hitpoint_lines = [line for line in block if line.startswith("hitpoints=")]
        require(hitpoint_lines == [f"hitpoints={hp}"],
                f"Between a Rock...: [{name}] hitpoints {hitpoint_lines} (want {hp})")
        lines = [f"attack={att}", f"strength={strength}", f"defence={defence}",
                 f"ranged={ranged}", f"magic={magic}", "huntmode=aggressive",
                 "param=attackrate,4", f"param=damagetype,^{style}_style",
                 "param=strengthbonus,0", "param=death_drop,null", *extra]
        if style != "crush":
            lines.append("param=attackrange,10")
        for line in lines:
            require(line in block, f"Between a Rock...: [{name}] lacks `{line}`")
    # The Being of Bordanzan is Talk-to only and never fought: no combat stats
    # (its record is whole in its home, docs/ORGANIZE.md: the name is there).
    require(not [l for l in _npc_block(text, "dwarf_rock_actual_demon") if l.startswith("hitpoints=")],
            "Between a Rock...: the Being of Bordanzan is never fought, it states no hitpoints")
    scorpion = _npc_block(_config(SCORPION_STATS_NPC), "scorpion")
    require("hitpoints=17" in scorpion, "Between a Rock...: the level-14 scorpion lost its block")
    realm = BETWEENAROCK_REALM.read_text()
    needles = ["[proc,dwarfrock_spawn_avatar]", "npc_add(0_37_77_7_25, $dwarfrock_avatar, 1000);",
               "[label,dwarfrock_avatar_attack]\n~npc_retaliate(0);\n@player_combat_start;",
               "%varbit_dwarfrock_quest = ^dwarfrock_avatar_defeated;"]
    for colour in ("", "_green", "_yellow"):
        needles.append(f"[ai_opplayer2,dwarf_rock_avatar_archer{colour}] ~npc_rangeattack;")
        needles.append(f"[ai_opplayer2,dwarf_rock_avatar_mage{colour}] ~npc_generic_magicattack;")
        for kind in ("warrior", "archer", "mage"):
            needles.append(f"[opnpc2,dwarf_rock_avatar_{kind}{colour}] @dwarfrock_avatar_attack;")
            needles.append(f"[ai_queue3,dwarf_rock_avatar_{kind}{colour}] ~dwarfrock_avatar_death;")
    require_text(realm, tuple(needles), "Between a Rock... Avatar fight")
    require("[ai_opplayer2,dwarf_rock_avatar_warrior" not in realm,
            "Between a Rock...: the Avatar of Strength is Crush, it stays on the melee default")


def _audited_row(row_id: str, scope: str, revisions: tuple[int, ...],
                 evidence: tuple[str, ...]) -> None:
    manifest = json.loads(MANIFEST.read_text())
    rows = [row for row in manifest["encounters"] if row["id"] == row_id]
    require(len(rows) == 1, f"manifest: expected exactly one {scope} row")
    require(rows[0]["implementation_status"] == "implementation-in-progress",
            f"{scope}: status drift")
    for key in evidence:
        require(bool(rows[0][key]), f"{scope}: empty evidence field {key}")
    pinned = {audit["revision"] for audit in rows[0]["source_audits"]}
    for revision in revisions:
        require(revision in pinned, f"{scope}: pinned Wiki audit {revision} drifted")


def _require_npc_lines(text: str, name: str, hitpoints: int, lines: tuple[str, ...],
                       scope: str) -> None:
    block = _npc_block(text, name)
    require(bool(block), f"{scope}: no [{name}] block")
    hitpoint_lines = [line for line in block if line.startswith("hitpoints=")]
    require(hitpoint_lines == [f"hitpoints={hitpoints}"],
            f"{scope}: [{name}] hitpoints {hitpoint_lines} (want {hitpoints})")
    for line in lines:
        require(line in block, f"{scope}: [{name}] lacks `{line}`")


def check_rum_deal() -> None:
    """Rum Deal's Evil spirit is a real fight (with no block it fought on the
    engine default's 10 hp: the committed ledger's `hp no bar -> 24/30` after
    one hit, dead in 16 ticks). Wiki Evil_spirit oldid 15199641; cache all.npc
    stat1..4 170/100/146/90 agrees."""
    _audited_row("quest-rum-deal", "Rum Deal", (15199641, 15275482),
                 ("source_audits", "npc_gamevals", "item_gamevals", "loc_gamevals",
                  "trigger_handlers", "loot_contract", "test_ids", "known_gaps"))
    _require_npc_lines(_config(RUMDEAL_NPC), "deal_evil_spirit", 90,
                       ("attack=170", "strength=146", "defence=100", "magic=1", "ranged=1",
                        "huntmode=aggressive", "param=huntrange,5", "param=attackrate,4",
                        "param=damagetype,^crush_style", "param=crushattack,0",
                        "param=strengthbonus,0", "param=stabdefence,0", "param=slashdefence,0",
                        "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0",
                        "param=elemental_weakness,^element_air",
                        "param=elemental_weakness_percent,30", "param=death_drop,ashes"),
                       "Rum Deal")
    spider = _npc_block(_config(SCORPION_STATS_NPC), "deal_fever_spiders1")
    require("hitpoints=40" in spider, "Rum Deal: the level-49 fever spider lost its block")
    require_text(RUMDEAL_COMBAT.read_text(), (
        "npc_add(^deal_multicontrol_coord, deal_evil_spirit, 1000);",
        "[opnpc2,deal_evil_spirit]\n~npc_retaliate(0);\n@player_combat_start;",
        "[ai_queue3,deal_evil_spirit]\nif (npc_findhero = true) {",
        "%varp_deal_quest = ^deal_told_kill_spider;",
        # b68-seam1: the page's max hit 28, not ~npc_melee_maxhit's 16.
        "[ai_opplayer2,deal_evil_spirit]",
        "~playerhit_n_melee(^crush_style, randominc(^deal_evil_spirit_melee_maxhit));",
    ), "Rum Deal Evil spirit fight")
    require_text(RUMDEAL_CONSTANT.read_text(), ("^deal_evil_spirit_melee_maxhit = 28",),
                 "Rum Deal Evil spirit max hit")
    require(not any("max hit 28 is not what" in gap for gap in
                    [row for row in json.loads(MANIFEST.read_text())["encounters"]
                     if row["id"] == "quest-rum-deal"][0]["known_gaps"]),
            "Rum Deal: the max-hit-28 known gap is closed (deal_combat.rs2 rolls it)")


def check_wanted() -> None:
    """Wanted!'s Solus Dellagar is a real fight (with no block he fought on the
    engine default's 10 hp: the committed ledger's `hp no bar -> 18/30,
    hitsplat 4`, dead in 8 ticks). Wiki Solus_Dellagar oldid 15204754; cache
    all.npc stat1..4 25/25/25/40 and its bonus params agree. The summoned
    Black Knight's block (wiki oldid 15324646) is pinned beside it."""
    _audited_row("quest-wanted", "Wanted!", (15204754, 15324646),
                 ("source_audits", "npc_gamevals", "item_gamevals", "trigger_handlers",
                  "loot_contract", "test_ids", "known_gaps"))
    text = _config(WANTED_NPC)
    _require_npc_lines(text, "wanted_solus_attackable", 40,
                       ("attack=25", "strength=25", "defence=25", "magic=1", "ranged=1",
                        "huntmode=aggressive", "param=huntrange,5", "param=attackrate,3",
                        "param=damagetype,^crush_style", "param=strengthbonus,16",
                        "param=stabdefence,5", "param=slashdefence,5", "param=crushdefence,5",
                        "param=magicdefence,72", "param=death_drop,null"),
                       "Wanted!")
    _require_npc_lines(text, "wanted_summoned_black_knight", 42,
                       ("attack=25", "strength=25", "defence=25", "param=attackrate,5",
                        "param=slashattack,18", "param=strengthbonus,16",
                        "param=death_drop,null"),
                       "Wanted!")
    # RSProx 4464 (docs/rsprox-analysis/quests/wanted.md): Solus turns attackable
    # where he stands after "YOU DIE NOW!" [4707]; his death and the sixth stop's
    # knight's are queued on the player; the knight is added beside them [4455].
    require_text(WANTED_HUNT.read_text(), (
        "npc_changetype(wanted_solus_attackable, 1000);\n    npc_setmode(opplayer2);",
        "[opnpc2,wanted_solus_attackable]\n~npc_retaliate(0);\n@player_combat_start;",
        "[ai_queue3,wanted_solus_attackable]\nif (npc_findhero = ^true) {\n"
        "    if (p_finduid(uid) = true) {\n        queue(wanted_solus_defeated, 0, 0);",
        "[queue,wanted_solus_defeated]\nif (%varbit_wanted_main ! ^wanted_hunt) {",
        "%varbit_wanted_main = ^wanted_final_battle;",
        "npc_add($knight, wanted_summoned_black_knight, 500);",
        "[ai_queue3,wanted_summoned_black_knight]",
    ), "Wanted! Solus fight")


# The test-fought npcs that fought on the engine default (matthew-mbp-m4-b68-seam1):
# (manifest quest name, .npc file under CONTENT, symbol, wiki oldid, hitpoints,
#  lines the block must carry; a leading "!" is a line it must NOT carry).
# Values: each npc's OSRS wiki Infobox Monster at the oldid, compared with its
# configs/osrs243/all.npc record (the block's own header cites both).
TEST_FOUGHT_NPC_BLOCKS: tuple[tuple[str, str, str, int, int, tuple[str, ...]], ...] = (
    ("Spirits of the Elid", "quests/quest_spiritsoftheelid/configs/spiritsoftheelid.npc", "elid_golem_white", 15338923, 80,
     ("attack=80", "strength=30", "defence=80", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,1", "param=slashdefence,300", "param=crushdefence,300", "param=magicdefence,300", "param=rangedefence,300")),
    ("Spirits of the Elid", "quests/quest_spiritsoftheelid/configs/spiritsoftheelid.npc", "elid_golem_grey", 15338925, 80,
     ("attack=80", "strength=30", "defence=80", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,300", "param=slashdefence,1", "param=crushdefence,300", "param=magicdefence,300", "param=rangedefence,300")),
    ("Spirits of the Elid", "quests/quest_spiritsoftheelid/configs/spiritsoftheelid.npc", "elid_golem_black", 15338922, 80,
     ("attack=80", "strength=30", "defence=80", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,300", "param=slashdefence,300", "param=crushdefence,1", "param=magicdefence,300", "param=rangedefence,300")),
    ("The Feud", "quests/quest_thefeud/configs/thefeud.npc", "feud_menap_toughguy", 15292989, 75,
     ("attack=85", "strength=50", "defence=50", "magic=80", "ranged=0", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,9", "param=strengthbonus,9", "param=rangebonus,0", "param=stabdefence,9", "param=slashdefence,8", "param=crushdefence,10", "param=magicdefence,0", "param=rangedefence,0")),
    ("The Feud", "quests/quest_thefeud/configs/thefeud.npc", "feud_bandit_toughguy", 15292988, 50,
     ("attack=59", "strength=80", "defence=50", "magic=0", "ranged=0", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,9", "param=crushattack,0", "param=strengthbonus,9", "param=rangebonus,0", "param=stabdefence,9", "param=slashdefence,8", "param=crushdefence,10", "param=magicdefence,0", "param=rangedefence,0")),
    ("Biohazard", "areas/area_ardougne_west/configs/mourner.npc", "mournerstew2", 15238134, 19,
     ("attack=10", "strength=10", "defence=10", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "!huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,3", "param=slashdefence,2", "param=crushdefence,4", "param=magicdefence,0", "param=rangedefence,0")),
    ("Mourning's End Part I", "quests/quest_mourningsendparti/configs/mend1.npc", "mourning_overpass_mourner", 15242506, 19,
     ("attack=8", "strength=8", "defence=8", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "!huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,6", "param=strengthbonus,2", "param=rangebonus,0", "param=stabdefence,6", "param=slashdefence,6", "param=crushdefence,9", "param=magicdefence,0", "param=rangedefence,0")),
    ("Recruitment Drive", "quests/quest_recruitmentdrive/configs/recruitmentdrive.npc", "rd_combat_npc_room_3", 15262507, 20,
     ("attack=18", "strength=18", "defence=15", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,5", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("Prying Times", "quests/quest_pryingtimes/configs/pryingtimes.npc", "sailing_charting_drink_crate_prying_times_effect_troll", 15200619, 25,
     ("attack=9", "strength=9", "defence=9", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    # No attackrate pin: the page's 5 is wrong. RSProx 4374 swings every six ticks, the cache's
    # 6, stated by npc/configs/npc_anims.generated.npc (a second statement fails the servpack).
    ("Below Ice Mountain", "quests/quest_belowicemountain/configs/belowicemountain.npc", "bim_golem_boss", 15200249, 40,
     ("attack=25", "strength=33", "defence=25", "magic=1", "ranged=1", "param=damagetype,^crush_style", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,20", "param=strengthbonus,50", "param=rangebonus,0", "param=stabdefence,40", "param=slashdefence,40", "param=crushdefence,0", "param=magicdefence,5", "param=rangedefence,30")),
    ("The Ribbiting Tale of a Lily Pad Labour Dispute", "quests/quest_ribbitingtale/configs/ribbitingtale.npc", "frog_quest_cuthbert_combat", 15207602, 1,
     ("attack=1", "strength=1", "defence=1", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("The Depths of Despair", "quests/quest_depthsofdespair/configs/depthsofdespair.npc", "hosidiusquest_snake", 15364396, 60,
     ("attack=30", "strength=20", "defence=20", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("Olaf's Quest", "quests/quest_olafsquest/configs/olafsquest.npc", "olaf2_ulfric", 15351186, 60,
     ("attack=100", "strength=100", "defence=82", "magic=1", "ranged=1", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Porcine of Interest", "quests/quest_porcineofinterest/configs/porcineofinterest.npc", "porcine_sourhog_second", 15275486, 40,
     ("attack=35", "strength=30", "defence=25", "magic=25", "ranged=35", "param=damagetype,^crush_style", "param=attackrate,5", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,20", "param=stabdefence,0", "param=slashdefence,30", "param=crushdefence,10", "param=magicdefence,30", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_anger_unicorn", 15199351, 200,
     ("attack=37", "strength=38", "defence=38", "magic=1", "ranged=1", "param=damagetype,^stab_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_fear_reaper", 15199746, 25,
     ("attack=39", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_confu_creeper", 15199269, 28,
     ("attack=42", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^stab_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_confu_creeper_fake1", 15199269, 28,
     ("attack=42", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^crush_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_hope_monst3", 15362688, 25,
     ("attack=38", "strength=36", "defence=39", "magic=1", "ranged=1", "param=damagetype,^stab_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_hope_monst2", 15362688, 25,
     ("attack=38", "strength=36", "defence=39", "magic=1", "ranged=1", "param=damagetype,^stab_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_hope_monst1", 15362688, 25,
     ("attack=38", "strength=36", "defence=39", "magic=1", "ranged=1", "param=damagetype,^stab_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_final_tolna1", 15199356, 37,
     ("attack=42", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^slash_style", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,50", "param=rangedefence,50")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_final_tolna2", 15199356, 37,
     ("attack=42", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^slash_style", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,50", "param=rangedefence,50")),
    ("A Soul's Bane", "quests/quest_soulsbane/configs/soulsbane.npc", "soulbane_final_tolna3", 15199356, 37,
     ("attack=42", "strength=41", "defence=40", "magic=1", "ranged=1", "param=damagetype,^slash_style", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,50", "param=rangedefence,50")),
    ("Troll Stronghold", "quests/quest_troll/configs/quest_troll.npc", "troll_prison_guard1_awake", 15326896, 90,
     ("attack=40", "strength=90", "defence=25", "magic=0", "ranged=0", "param=damagetype,^crush_style", "param=attackrate,6", "!huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,20", "param=strengthbonus,20", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,10", "param=magicdefence,200", "param=rangedefence,200")),
    ("Troll Stronghold", "quests/quest_troll/configs/quest_troll.npc", "troll_prison_guard2_awake", 15326895, 90,
     ("attack=40", "strength=90", "defence=25", "magic=0", "ranged=0", "param=damagetype,^crush_style", "param=attackrate,6", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,20", "param=strengthbonus,20", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,10", "param=magicdefence,200", "param=rangedefence,200")),
    ("Shilo Village", "quests/quest_zombiequeen/configs/zombiequeen.npc", "zq_mainzombie1", 15199510, 70,
     ("attack=85", "strength=80", "defence=80", "magic=0", "ranged=0", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
    ("Shilo Village", "quests/quest_zombiequeen/configs/zombiequeen.npc", "zq_mainzombie2", 15199510, 70,
     ("attack=58", "strength=54", "defence=58", "magic=0", "ranged=0", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,15", "param=crushattack,0", "param=strengthbonus,15", "param=rangebonus,0", "param=stabdefence,5", "param=slashdefence,5", "param=crushdefence,5", "param=magicdefence,5", "param=rangedefence,5")),
    ("Shilo Village", "quests/quest_zombiequeen/configs/zombiequeen.npc", "zq_mainzombie3", 15199510, 80,
     ("attack=85", "strength=80", "defence=80", "magic=0", "ranged=0", "param=damagetype,^slash_style", "param=attackrate,4", "huntmode=aggressive", "param=stabattack,0", "param=slashattack,0", "param=crushattack,0", "param=strengthbonus,0", "param=rangebonus,0", "param=stabdefence,0", "param=slashdefence,0", "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0")),
)


def check_test_fought_npc_blocks() -> None:
    """Every npc a quest test fights carries its sourced stat block (b68-seam1:
    29 of them had none and fought at the engine default's 10 hp and 1/1/1 --
    spiritsoftheelid's 80-hp white golem read `hp no bar -> 18/30` after one
    hit of 4). Each block cites its oldid, and the manifest row pins it."""
    manifest = {row["name"]: row for row in json.loads(MANIFEST.read_text())["encounters"]}
    texts: dict[str, str] = {}
    for quest, path, symbol, oldid, hitpoints, lines in TEST_FOUGHT_NPC_BLOCKS:
        scope = f"{quest} [{symbol}]"
        if path not in texts:
            # The table's paths predate the revision folder: they are osrs243's.
            texts[path] = _config(CONTENT / "osrs243" / path)
        text = texts[path]
        require(f"oldid {oldid}" in text, f"{scope}: {path} does not cite wiki oldid {oldid}")
        block = _npc_block(text, symbol)
        require(bool(block), f"{scope}: no [{symbol}] block in {path}")
        hitpoint_lines = [line for line in block if line.startswith("hitpoints=")]
        require(hitpoint_lines == [f"hitpoints={hitpoints}"],
                f"{scope}: hitpoints {hitpoint_lines} (want {hitpoints})")
        for line in lines:
            if line.startswith("!"):
                require(line[1:] not in block, f"{scope}: carries `{line[1:]}` (the page says no)")
            else:
                require(line in block, f"{scope}: lacks `{line}`")
        row = manifest.get(quest)
        require(row is not None, f"{scope}: no manifest row named {quest!r}")
        pinned = {audit["revision"] for audit in row["source_audits"]}
        require(oldid in pinned, f"{scope}: manifest row does not pin oldid {oldid}")
        require(any(entry.startswith(f"{symbol}:") for entry in row["npc_gamevals"]),
                f"{scope}: manifest row has no npc_gamevals entry for {symbol}")


def check_taleoftherighteous() -> None:
    """Tale of the Righteous' Corrupt Lizardman is a real fight (with no block it
    fought on npc_default.npc's 10 hp). Levels and bonuses are the cache record's
    (id 8000: stat1..5 38/38/38/50/38, strengthbonus 20, rangeattack 22,
    rangebonus_ammo 20, stab -10 / slash 25; no melee attack bonus, so the wiki's
    "attack bonus 22" is the ranged one), max hit 6 both styles. RSProx 4425: no
    huntmode until the entrance scene lets it go (~tor_boss_engage), poison 15,
    Bones and 3 Xerician fabric always. It is met in the player's own copy of
    m18_155, and its death writes the altar stage from the npc's own queue."""
    base = CONTENT / "osrs243/quests/quest_taleoftherighteous"
    block = _npc_block(_config(base / "configs/taleoftherighteous.npc"),
                       "shayzienquest_lizardman_boss")
    for line in ("hitpoints=50", "attack=38", "strength=38", "defence=38", "magic=1",
                 "ranged=38", "param=huntrange,5",
                 "param=attackrate,4", "param=damagetype,^crush_style",
                 "param=crushattack,0", "param=strengthbonus,20",
                 "param=rangeattack,22", "param=rangebonus,0",
                 "param=stabdefence,-10", "param=slashdefence,25",
                 "param=crushdefence,0", "param=magicdefence,0", "param=rangedefence,0",
                 "param=poison_severity,15", "param=death_drop,bones"):
        require(line in block, f"Tale of the Righteous: [shayzienquest_lizardman_boss] lacks `{line}`")
    require("huntmode=" not in block,
            "Tale of the Righteous: the boss hunts before its entrance scene lets it go")
    boss = (base / "scripts/tor_boss.rs2").read_text()
    require_text(
        boss,
        ("[opnpc2,shayzienquest_lizardman_boss]\n@player_combat_start;",
         "[apnpc2,shayzienquest_lizardman_boss]\n@player_combat_start_ap;",
         "[proc,tor_boss_engage]",
         "npc_sethuntmode(1);",
         "[ai_queue3,shayzienquest_lizardman_boss]",
         "%varbit_shayzienquest = ^tor_altar;",
         "~npc_default_death;"),
        "Tale of the Righteous boss fight",
    )
    require(boss.count("obj_add(npc_coord, xeric_fabric, 1, ^lootdrop_duration);") == 3,
            "Tale of the Righteous: the boss no longer drops 3 Xerician fabric")
    require_text(
        (base / "scripts/tor_cave.rs2").read_text(),
        ("npc_add(~tor_cave_tile($handle, 1172, 9948), shayzienquest_lizardman_boss, 3000);",
         "~map_instance_from_square(^tor_cave_template)"),
        "Tale of the Righteous cave fight",
    )
    archive = (base / "scripts/tor_archive.rs2").read_text()
    require_text(
        archive,
        ("[opnpc1,shayzienquest_puzzle_piece]", "[opnpc2,shayzienquest_puzzle_piece]",
         "[proc,tor_device_cast](int $spell, dbrow $spell_data)",
         "~map_instance_from_square(^tor_prison_template)"),
        "Tale of the Righteous strange device",
    )
    require("~pvm_spell_fail" not in archive.split("[proc,tor_device_cast]")[1].split("[proc,tor_device_hit]")[0],
            "Tale of the Righteous: the device's cast calls ~pvm_spell_fail, which retaliates and walks it at the player")
    require("~tor_device_cast($spell, $spell_data);" in
            (CONTENT / "osrs243/skill_combat/scripts/player/player_magic.rs2").read_text(),
            "Tale of the Righteous: ~pvm_default_spell no longer hands the Strange Device its spells")


def check_quest_progress_varps() -> None:
    """A quest's progress varp (or its varbit's carrier) is transmit=yes scope=perm.

    ToriRSServer_WorldMarkVarp sends only `transmit=yes` varps and
    torirs_server_save.c saves only `scope=perm` ones, and an undeclared varp is
    neither -- the quest list, the journal and `t.var.server` read a confident
    0 and every logout resets the quest (One Small Favour, parity2b).
    QUEST_AUTHORING.md: declare the carrier protect=no / transmit=yes /
    scope=perm in the quest's own configs/*.varp; LostCity declares every
    quest progress varp scope=perm (quest_cook.varp `[cookquest]`).
    """
    misses, _ = quest_progress_varp_sweep()
    require(not misses,
            "quest progress varps must be transmit=yes scope=perm:\n  " +
            "\n  ".join(f"{q}: %{n}{via}: {state}" for q, n, via, state in misses))


def print_sweeps() -> int:
    misses, exempt, count = opnpc2_combat_start_sweep()
    print(f"trap 31 sweep: {count} name-specific [opnpc2]/[apnpc2] bindings, "
          f"{len(misses)} miss(es), {len(exempt)} exempt")
    for trigger, name, path, line in misses:
        print(f"  MISS [{trigger},{name}] {path}:{line}")
    for trigger, name, path, line, reason in exempt:
        print(f"  exempt [{trigger},{name}] {path}:{line} -- {reason}")
    twin_misses, twin_exempt, gated = apnpc2_twin_sweep()
    print(f"apnpc2 twin sweep: {gated} gated [opnpc2] attack bindings, "
          f"{len(twin_misses)} miss(es), {len(twin_exempt)} exempt")
    for name, path, line, why in twin_misses:
        print(f"  MISS [opnpc2,{name}] {path}:{line} -- {why}")
    for name, path, line, reason in twin_exempt:
        print(f"  exempt [opnpc2,{name}] {path}:{line} -- {reason}")
    varp_misses, checked = quest_progress_varp_sweep()
    print(f"progress varp sweep: {checked} progress var(s), {len(varp_misses)} miss(es)")
    for quest, name, via, state in varp_misses:
        print(f"  MISS {quest}: %{name}{via}: {state}")
    return 1 if misses or twin_misses or varp_misses else 0


def main() -> int:
    if "--sweeps" in sys.argv[1:]:
        return print_sweeps()
    try:
        check_manifest()
        check_delrith()
        check_owned_npc_runtime()
        check_witches_experiment()
        check_fight_arena()
        check_hazeel_cult()
        check_grand_tree()
        check_underground_pass()
        check_observatory_quest()
        check_tourist_trap()
        check_watchtower()
        check_legends_quest()
        check_big_chompy()
        check_elemental_workshops()
        check_nature_spirit()
        check_priest_in_peril()
        check_regicide()
        check_tai_bwo_wannai_trio()
        check_troll_stronghold()
        check_shades_of_mortton()
        check_fremennik_trials()
        check_horror_from_the_deep()
        check_monkey_madness_i()
        check_haunted_mine()
        check_troll_romance()
        check_in_search_of_the_myreque()
        check_creature_of_fenkenstrain()
        check_roving_elves()
        check_ghosts_ahoy()
        check_one_small_favour()
        check_contact()
        check_swansong()
        check_troubledtortugans()
        check_ascent_of_arceuus()
        check_anothersliceofham()
        check_meatandgreet()
        check_twilightspromise()
        check_theeyesofglouphrie()
        check_dreammentor()
        check_taleoftherighteous()
        check_shadow_of_the_storm()
        check_between_a_rock()
        check_rum_deal()
        check_wanted()
        check_test_fought_npc_blocks()
        check_opnpc2_combat_start()
        check_apnpc2_twins()
        check_quest_progress_varps()
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as error:
        print(f"quest combat contract: {error}", file=sys.stderr)
        return 1
    print("quest combat contract: 145-unit ledger, ownership runtime, Delrith, Witch's experiment, Fight Arena, Hazeel Cult, The Grand Tree, Underground Pass, Observatory Quest, The Tourist Trap, Watchtower, Legends' Quest, Big Chompy Bird Hunting, Elemental Workshops I/II, Nature Spirit, Priest in Peril, Regicide, Tai Bwo Wannai Trio, Troll Stronghold, Shades of Mort'ton, The Fremennik Trials, Horror from the Deep, Monkey Madness I, Haunted Mine, Troll Romance, In Search of the Myreque, Creature of Fenkenstrain, Roving Elves, Ghosts Ahoy, One Small Favour, Contact!, Swan Song, Troubled Tortugans, The Ascent of Arceuus, Another Slice of H.A.M., Meat and Greet, Twilight's Promise, The Eyes of Glouphrie, Dream Mentor, Tale of the Righteous, Shadow of the Storm, Between a Rock..., Rum Deal and Wanted!, the 29 test-fought npc stat blocks, plus the repo-wide trap 31 [opnpc2]/[apnpc2] combat-start sweep, the gated-[opnpc2] [apnpc2]-twin sweep and the quest progress-varp transmit/perm sweep (ok)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
