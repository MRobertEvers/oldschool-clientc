#!/usr/bin/env python3
"""test_names.py's own test: small Lua against a small content, each finding named."""

import os
import sys
import tempfile

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
import test_names  # noqa: E402


class Few(test_names.Content):
    """A content of a few names, in the shape Content reads from a tree."""
    def __init__(self):
        self.world, self.tree, self.bare = "few", None, {}
        self.names = {kind: set() for kind in test_names.PACKS + ("interface", "component")}
        self.names["obj"] = {"coins", "airrune", "1dosebrew", "2dosebrew"}
        self.names["npc"] = {"hans"}
        self.names["loc"] = {"door"}
        self.names["stat"] = {"attack"}
        self.names["varp"] = {"varp_cookquest"}
        self.names["varbit"] = {"varbit_guard_1", "varbit_guard_2", "varbit_vials"}
        self.names["component"] = {"box:close"}
        self.constants = {"cook_started"}
        self.carriers = {"varp_carrier"}
        self.names["varp"].add("varp_carrier")
        self.procs = {"complete": ["dbrow"], "stageup": ["npc", None]}
        self.engine = {"give", "setvar", "setlevel", "goto"}
        self.spoken = {"obj": {"air_rune"}, "npc": set()}


DRIVER = """
local QD = {}
function QD.cheat(text) return api_drive.cheat(text) end
function QD.exec(name, verb, ...) return verb(...) end
QD.inv = {}
function QD.inv.count(name)
    local r, id = api_drive.symbol("obj", name)
    return r, id
end
QD.player = {}
function QD.player.by_symbol(kind, name) return api_drive.symbol(kind, name) end
function QD.player.click_loc(loc) return QD.player.by_symbol("loc", loc) end
function QD.player.equip_all(list) for _, item in ipairs(list) do QD.inv.count(item.name) end end
QD.var = {}
function QD.var.server(name)
    if api_drive.symbol("varbit", name) == "ok" then return 1 end
    return api_drive.symbol("varp", name)
end
QD.ui = {}
function QD.ui.widget(sym) return api_drive.component(sym, nil) end
"""

# (a line of a test's run(t), the names it must be told of)
CASES = [
    ('t.inv.count("coins")', []),
    ('t.inv.count("coin")', ["coin"]),
    ('t.exec("row", t.inv.count, "coin")', ["coin"]),
    ('t.exec("row", t.player.click_loc, "hans")', ["hans"]),
    ('t.player.equip_all({ { name = "coins" }, { name = "crown" } })', ["crown"]),
    ('for _, o in ipairs({ "coins", "crown" }) do t.inv.count(o) end', ["crown"]),
    ('local want = { coins = 1, crown = 2 } for o, n in pairs(want) do t.inv.count(o) end', ["crown"]),
    ('local function has(o) return t.inv.count(o) end has("crown")', ["crown"]),
    ('t.var.server("varp_cookquest") t.var.server("varbit_vials")', []),
    ('t.var.server("cookquest")', ["cookquest"]),
    ('t.var.server("varbit_guard_" .. n)', []),
    ('t.var.server("varbit_gard_" .. n)', ["varbit_gard_<?>"]),
    ('t.var.server(string.format("varb%d_guard_%d", 9000 + n, n))', ["varb%d_guard_%d"]),
    ('for _, n in ipairs({ "1", "2", "3" }) do t.var.server("varbit_guard_" .. n) end', ["varbit_guard_3"]),
    ('for _, a in ipairs({ "1", "2" }) do for _, b in ipairs({ "a", "" }) do t.var.server("varbit_guard_" .. a .. b) end end', []),
    ('local detail = "varp_cookquest = " .. n', []),
    ('local detail = "varp8023_vials = " .. n', ["varp8023_vials"]),
    ('t.cheat("::setvar varp_cookquest ^cook_started")', []),
    ('t.cheat("::setvar varp_cookquest ^cook_begun")', ["^cook_begun"]),
    ('t.cheat("::setvar varp8023_vials 1")', ["varp8023_vials"]),
    ('local setup = { "::give coins 5", "::give crown 1", "::give air_rune 2" }', ["crown"]),
    ('local function give(what) t.cheat("::give " .. what .. " 1") end give("coins") give("crown")', ["crown"]),
    ('t.cheat("::setlevel atack 5")', ["atack"]),
    ('t.cheat("::setlevel attack 5") t.cheat("::setlevel attack 120")', ["120"]),
    ('t.cheat("::setvar varp_carrier 5")', ["varp_carrier"]),
    ('t.cheat("::stageup hans 3") t.cheat("::stageup bob 3")', ["bob"]),
    ('t.cheat("::closeall")', ["::closeall"]),
    ('t.check("::give coins -> " .. x)', []),
    ('t.ui.widget("box:close") t.ui.widget("box:shut")', ["box:shut"]),
    ('t.inv.count("crown") -- names-exempt: absent on purpose', []),
    ('t.inv.count("crown") t.inv.count("cap") -- names-exempt: /^cap$/ absent on purpose', ["crown"]),
]


def told(line):
    with tempfile.TemporaryDirectory() as folder:
        driver, test = os.path.join(folder, "driver.lua"), os.path.join(folder, "case.lua")
        with open(driver, "w", encoding="utf-8") as out:
            out.write(DRIVER)
        with open(test, "w", encoding="utf-8") as out:
            out.write("return { run = function(t)\n    %s\nend }\n" % line)
        reader = test_names.Reader(Few())
        reader.load(driver, reader.driver_scope)
        reader.load(test)
        reader.run()
        return sorted(name for _, _, name in reader.found)


def main():
    wrong = 0
    for line, want in CASES:
        got = told(line)
        if got != sorted(want):
            wrong += 1
            print("FAIL %s\n     told of %s, want %s" % (line, got, sorted(want)))
    print("test_names_test: %d of %d case(s) pass" % (len(CASES) - wrong, len(CASES)))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
