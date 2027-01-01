-- The bank's looting bag, and the quest list while something attacks.
-- * The bag's contents go out as the bank opens, and its grid's rows deposit them: one, then
--   "Deposit loot" the rest (bank_deposit.rs2; the grid's ops are bankside_bag_draw's).
-- * A quest opened from the list is refused for 8 ticks after an npc's swing and not after
--   the player's own (RSProx 4410..4731; quest_journal.rs2).
return {
    id = "shared_screens",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = { "::clearinv" },
    run = function(t)
        local function said(text)
            local _, lines = t.msg.last(8)
            for _, l in ipairs(lines or {}) do if tostring(l.text):find(text, 1, true) then return true end end
            return false
        end
        local function refusals()
            local n = 0
            local _, lines = t.msg.last(30)
            for _, l in ipairs(lines or {}) do if tostring(l.text) == "You can't do that right now." then n = n + 1 end end
            return n
        end
        t.ticks(2)
        t.cheat("::shared_screens_fill", false) t.ticks(1)
        t.check("bag.filled", said("bag bones=5 coins=300 bank bones=0 coins=0"), "the bag holds 5 bones and 300 coins")
        t.chat.drain()
        t.cheat("::shared_screens_one", false) t.ticks(1)
        t.check("bag.one", said("bag bones=4 coins=300 bank bones=1 coins=0"), "Deposit-1 on the bones")
        t.chat.drain()
        t.cheat("::shared_screens_all", false) t.ticks(1)
        t.check("bag.all", said("bag bones=0 coins=0 bank bones=5 coins=300"), "Deposit loot")
        t.chat.drain()
        t.cheat("::shared_screens_quest 7", false) t.ticks(1)
        t.check("quest.refused", said("You can't do that right now."), "7 ticks after an npc's swing")
        local before = refusals()
        t.cheat("::shared_screens_quest 8", false) t.ticks(1)
        t.check("quest.opens", refusals() == before, "8 ticks after: no second refusal")
    end,
}
