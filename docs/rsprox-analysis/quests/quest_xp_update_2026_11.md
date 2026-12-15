# Quest XP rewards added on 3 November 2026: checklist

Source: the Old School newspost "Quest Month Kick Off, TFA Tweaks & More"
(https://secure.runescape.com/m=news/quest-month-kick-off-tfa-tweaks--more?oldschool=1),
section "Quest XP Rewards", table "Quests | XP Rewards Added". It lists 18
quests that gave no XP before. Each was checked against:
- the wiki (`?action=raw`, 2026-12-02): the quest's Rewards section, the quest
  and NPC transcripts, and the lamp item pages;
- the wiki's reward scroll screenshots. 16 of the 18 were uploaded after the
  update (the API's `imageinfo` timestamps) and read for their exact rows;
- every RSProx recording that shows it.

Code (OSRS-Content `osrs-content/server/scripts/`):
- `quests/scripts/quest_xp_rewards.rs2`: the fixed XP, the back pay and the login line.
- `quests/scripts/quest_xp_lamps.rs2`: the five lamps.
- `shop/lost_property/scripts/perdu.rs2`: Perdu's talk and shop.
- `areas/area_lumbridge/scripts/lumbridge_guide.rs2`: the Lumbridge Guide.

Test: `test/quests/quest_xp_update.lua` (102/102 on scriptrun).

## The eighteen

Scroll rows below are the post-update screenshots, in order, after the quest-point row.

| # | Quest | Reward | Scroll rows | Paid where |
|---|---|---|---|---|
| 1 | Demon Slayer | 2 lamps × 1,000, combat or Prayer | Silverlight (image from 2021) | Aris only (newspost; RSProx 4465 [192..221]) |
| 2 | Romeo & Juliet | lamp, 500 any skill | An Antique Lamp | completion; Romeo if owed |
| 3 | Shield of Arrav | lamp, 500 any skill | An Antique Lamp / 600 Coins | completion; King Roald if owed (4635 [7510..7876]) |
| 4 | Ernest the Chicken | lamp, 500 any skill; coins now 500 | An Antique Lamp / 500 Coins | completion; Veronica if owed (4513) |
| 5 | Prince Ali Rescue | 500 Smithing, 500 Crafting | 500 Smithing XP / 500 Crafting XP / 700 Coins / Free use of the / Al Kharid Toll Gate | completion |
| 6 | Black Knights' Fortress | 2 lamps × 1,000, combat or Prayer | 2 Antique Lamps / 2,500 Coins | completion; Sir Amik if owed |
| 7 | Pirate's Treasure | 800 Cooking | 800 Cooking XP / One-Eyed Hector's Treasure | completion |
| 8 | Rune Mysteries | 500 Runecraft | 500 Runecraft XP / An Air Talisman / Rune Essence Mine Access | completion |
| 9 | The Corsair Curse | 1,200 Firemaking | 1,200 Firemaking XP / Corsair Cove Bank Access | completion |
| 10 | Below Ice Mountain | 1,200 Mining | 1,200 Mining XP / 2,000 Coins / Access to the Ruins of / Camdozaal | completion |
| 11 | Clock Tower | 1,000 Firemaking | 1,000 Firemaking XP / 500 Coins | completion |
| 12 | Family Crest | 2,000 Mining, Smithing, Crafting | (RSProx 4682 [4141]) | completion |
| 13 | Lost City | 1,500 Woodcutting, Crafting | Access to Zanaris / 1,500 Woodcutting XP / 1,500 Crafting XP (and 4591 [1339]) | completion |
| 14 | Merlin's Crystal | 1,000 Firemaking | 1,000 Firemaking XP / Excalibur | completion |
| 15 | Sheep Herder | 1,000 Hunter | 1,000 Hunter XP / 3,100 Coins (and 4685) | completion |
| 16 | Tale of the Righteous | 1,500 Mining | 1,500 Mining XP / 8,000 Coins / A Memoir Page | completion |
| 17 | Throne of Miscellania | 1,000 WC, Mining, Fishing, Farming | the four XP rows / Management of Miscellania | completion |
| 18 | Troll Stronghold | 2,000 Agility | 2,000 Agility XP / A Law Talisman | completion |

## Characters who finished a quest before the update

- **Fixed XP: Perdu or the Lumbridge Guide.** RSProx index 4465 [58..81]:
  - The opener (chathap2), then a box listing what is owed.
  - "Claim your owed XP?", answered "Yes please." / "No thanks.".
  - The XP lands on the tick "There you go." opens; Perdu's menu follows with no greeting.
  - The list reads "N Skill XP. " per skill: free-to-play skills alphabetically,
    then Agility, Farming, Hunter (4465 [64], and the wiki's Lumbridge Guide transcript).
- **What is owed:** a finished quest whose bit in `%varp_torirs_quest_xp_paid`
  (server-side only) is clear. Every completion sets its bit.
- **The login line** (4465 [0]) while anything is owed.
- **The lamps:** from the quest's NPC.
  - Each lamp has its own cache varbit and obj. A lamp is owed while the quest
    is done and the lamp is neither used nor held.
  - The gift needs room for every lamp owed (4465 [177], [192..195]).
  - Any-skill lamps open xpreward 240 (4635 [7862]). Combat lamps open the
    two-page chat menu (4465 [205]; page two is 4129 [802]).

## Perdu (RSProx index 3161, rev 232; 4465, 4523, 3261, 3371)

Talk, every page on its recorded mood:
- The greeting (chatquiz4), then "What would you like to say?" with four rows:
  - "Why do you charge…": chatang1, then chatsad4 and chatshifty2, then a
    two-row menu (Show me / No thanks).
  - "Show me what you've found.": chatneu1, then the shop.
  - "About items that break…": chatsad1, then chatneu3, then "Can you fix
    them?" (chatshifty2) or "Can you stop them vanishing…" (chatshifty4, a
    mesbox, then chathap3).
  - "No thanks.": chathap1.
- Trade opens the shop directly.
- An item used on him gets "I can't help you with that item…" (chatsad3).

The shop is drawn by the cache: interface 557, clientscript 226, items in
`enum_767`, prices in `enum_768`. The server sends two bitmasks of the slots
offered, and the slot to scroll to. Recorded buy branches, all ported:
- **A one-copy item:** pay, then add the item, then reopen the shop with that slot selected. The slot leaves the list once held (3161 [7955], [9797]).
- **Full pack:** "You don't have space to take that." (3161 [8143]).
- **Not enough coins:** "That costs N coins." and the shop closes (3161 [8310]). Coins carried are used first, then the bank.
- **Multiple-copy items:** the quantity panel, mode 20, max 28 (3161 [9654], 3371 [1786]).
- **A multiple-copy item already owned:** "You already own this item." with "Buy more…" / "…don't ask me again." / "Don't buy any more." (3161 [11348]; `varbit_perdu_buy_multiple_warning`).
- **Mage Arena cape:** a god menu first (3161 [9651]).
- **Ava's device:** a device menu first (3161 [11360]).

Which slots are offered: the wiki's rule (not owned, except the "multiple
items") and a requirement per slot. All are consistent with the four recorded
masks (3161, 3261, 3371, 1168). The god books are offered only when completed,
which is what the 3161 mask requires.

## Lumbridge Guide

- **Recorded:** the five-row menu and the Zanik greeting (4523 [3735..3744]).
- **From the wiki transcript:**
  - the first-time greeting (`varbit_lumbridge_guide_met`);
  - the owed-XP offer before his menu;
  - every current answer and the "More options..." page;
  - the lost Amulet of the Eye;
  - the Temple of the Eye locket exchange (`varb13809`, `varb13810`).
- **Quest suggestions:** the historical starter-quest answers, since the wiki
  has no current text for "I'm looking for a quest to go on."
- **Not recorded:** the moods of everything outside the five-row menu.

## Fixed on the way

- **The quest journal was a main modal.** Every recorded mount (1,718, rev
  231..243) is a floater overlay with `script2523(false, n)`. As a main modal
  it took the chatbox down and left a level-up box's script parked, so Below
  Ice Mountain's player could not talk to Ramarno after the new Mining XP.
  It now mounts as recorded.
- **Ernest pays 500 coins** (the post-update scroll); 300 was the pre-update
  payment (4363 [620]).
- **Tests updated to the new scrolls:** haunted, runemysteries and misc. Below
  Ice Mountain's test continues the level-up box, as Horror from the Deep's does.

## Still unverified (what would settle it)

- **Romeo's and Sir Amik's lamp lines:** the text is the wiki's; no recording
  shows either (0 index hits) and the wiki gives no moods. A recording of
  either talk after 3 November would settle them.
- **Lamps at completion with a full pack:** they wait with the NPC. No recording shows this.
- **Perdu:**
  - Requirement stages the wiki does not state (marked UNVERIFIED in `perdu.rs2`):
    the Mage Arena cape, Lunar, Boots of lightness, Cape of Legends and Thread of Elidinis slots.
  - The diary tier sold: here the highest completed.
  - Where the Ava's assembler row sits in its menu.
  - The imbued cape's menu.
- **Never offered, because the tree lacks the content:** Ghostly robes (Curse
  of the Empty Lord), the Books of War, Law and Darkness (no pages), and the
  Colossal blade (Giants' Foundry shop).
- **Not ported:** Perdu's repairs and Trouver locks of PvP-breakable items. The
  POH is not counted as owning an item.
- **The Lumbridge Guide:**
  - The wiki's picture boxes are plain message boxes (no recorded graphic ids).
  - His combat answer names Captain Harlan, an npc this tree does not have.
