# Logout: what Jagex's server does, from RSProx

Survey: `tools/rsprox/rsprox_verb_survey.py --click logout:logout --click 182:8
--answer '^\[logout' --summary` over every cached transcript
(`~/.rsprox-index-cache/home-default`, 1451 transcripts, 1622 presses, 2026-12-09).
Both spellings of the button are needed: rev-227 transcripts print `com=182:8`,
and the Leagues V Inferno sessions are all rev 227.

Sessions are index ids. `[n]` is a tick.

## 1. The plain logout

1545 of the presses are answered with `logout_withreason reason=requested`, mostly 0-1
ticks after the press. Nothing else is sent first. The client keeps its 250-cycle
(5 s) window open, and a socket close inside it counts as the logout (deob
`client.field865`, `Statics.method6722`).

## 2. Engine holds (`p_preventlogout`)

Every refusal is a `type=engine` message (chat type 4), never a game message.
It is sent once per hold, on the first press the hold refuses, and is sent
again only if the hold is re-armed. Presses after that get no answer.

| line | armed by | length | evidence |
|---|---|---|---|
| You can't log out until 10 seconds after the end of combat. | every hit received | 16 ticks | 124 lines; index 3352: last hit [182], presses [183..196] refused (line at [183] only), [199] logs out |
| You cannot logout at the start of a wave! | Inferno and TzHaar-Ket-Rak challenges: "Wave completed!" (unless the pause took) | 20 ticks | index 119 W[64] -> [84]; 2094 W[263]: [282] refused, [283] out; 2085, 2086, 117 |
| You cannot logout at the start of a wave! | Colosseum: the wave start | unrecorded | index 1162 [245]: Yes on the chatmenu on the "Wave: 5" tick, refused |
| You need to wait a few moments before you can log out. | unknown | unknown | index 206 [1255] (15 ticks after a kill, Leagues); 4043 [5207] (just after the Prison Pete random event) |

A hit inside a wave hold replaces it with the combat line (index 117 [53] -> [55..63]),
which is what re-arming `p_preventlogout` does.

## 3. Minigames that answer the button first

**Inferno (35_83, 128 presses; varbit 1548 = 0 none, 1 requested, 2 paused).** The
first press in a wave is a pause request: varbit 1548 0->1 and a red gamemessage, "Your
logout request has been received. The minigame will be paused at the end of this
wave.<br>If you try to log out before that, you will have to repeat this wave."
On "Wave completed!" 1548 goes 1->2 and the game sends "The Inferno has been paused. You
may now log out." It does not log the player out. A press while paused logs out at
once (index 103 [228], 2093 [49]). Wave 69 sends "This is the final wave. If you try to
log out before the end, you will have to repeat this wave." (index 109 [5114]); the next
press logs out [5116], because the hold from wave 68 has expired (W [5084] + 20).

**Colosseum.** The button opens chatmenu 219 ("Yes.|No.", busy varbit 12393 on).
Before any wave the question is "Are you sure you wish to log out?" (index 1226
[557]). After a wave has been completed it adds "<br>You will lose any rewards you
may have earned in the Colosseum." (index 1161 [271], 1162 [243]). No closes it
(1226 [559]). Yes logs out the next tick with nothing in between, and in particular
no teleport (1226 [561..562], 1161 [273]).

**Fight Caves.** No recorded press inside the cave. All 1451 cached transcripts were
tallied for every logout line on 2026-12-09 (build/logout_private/logout_clicks.py over
the 37 sessions that enter square 9551): none has a Fight Caves request or pause line.
Index 549 is the nearest: a six-hour kick at [36004], after the run had ended. The
pause line is RuneLite's own regex, "The (?:Inferno|Fight Cave) has been paused. You
may now log out." (infernostats ChatHandler.java:47), and varbit 1548 is named
`tzhaar_fightcave_logout`: the Inferno's pause is this cave's mechanism. The request
line and the wave-start hold are taken from the Inferno.

## 4. Logouts the server starts (`reason=kicked`)

- **Idle:** `kicked` after about 500 ticks with no client input (many sessions,
  43xx-47xx). Older sessions show 2500-3000 ticks, which is RuneLite's logout-timer
  setting raising the client's own timeout. The CLIENT decides: after 15000 cycles
  of mouse and keyboard idle it opens its window and sends IDLE (deob
  client.java:9616). The server answers.
- **Six hours:** index 549, 1144, 1748 are kicked about 36000 ticks in, after
  "<col=7f007f>You will be logged out in approximately 30 / 10 / 5 minutes. Make sure
  you move to a safe area or log out now." The warnings land on session ticks 33000,
  35000 and 35500 exactly. The kick is a request: index 549 goes at [36004], and two
  others at [36093] (a dialogue open) and [36107] (in combat).

**"You need to wait a few moments before you can log out."** (engine, type 4). Four
sessions in the index have it: 206, 1154, 2162 and 4043, and all four are Leagues
worlds. In the two cached ones a League task had just completed: index 206 has the
task at [1239], the refusal at [1255] and the logout at [1258]; index 4043 has the
Prison Pete task at [5193] and the refusal at [5207]. Nothing else is common to them:
206 is in combat, 4043 has just dropped an item and is not. So the hold belongs to
the League task, with a length between 17 and 19 ticks. We have no League task system,
so there is nothing in base content to hang it on. It belongs in a Leagues lane.

## 4a. The engine's own procedure (LostCity `World.processLogouts`)

Ported 2026-12-09 into `phase_logouts` (torirs_server_world.c):

- **Forced:** everyone on a shutdown (told `updating`, reason 2), and a player the
  world has heard nothing from for `no_response_ticks`. A force skips
  `p_preventlogout`, but still waits for the player's queues and access.
- **Idle request:** `no_connection_ticks` with no connection. A request waits out
  any hold and sends no message.
- **The two clocks** are the revision's revconfig `[logout]` section
  (`ToriRSServer_LogoutClocksLoad`). LostCity's are 50 and 100 ticks (30 s, 60 s);
  osrs243 gives both 500 (five minutes), at the owner's word (2026-12-09), so a
  dropped connection or a hidden tab keeps its player in the world for five
  minutes. A revision whose revconfig does not state them runs LostCity's.
- **The client's IDLE** packet is an idle request too, told `kicked`.
- **Invalid while logging out:** a player the logout phase is holding or has let go
  is not valid (`ToriRSServer_PlayerIsValid`, the reference's `isValid`). Npc hunts,
  `huntall`, interaction targets and npc combat targets skip them.
- **`[logout]` runs in the phase,** on the tick the logout goes ahead, as
  `World.ts:780` does just before `removePlayer`. It used to run only in the host's
  teardown, a tick or more later. Once the player was invalid, that left a minigame
  arena standing with nobody its npcs could find: the Inferno's pillar timer stopped
  on `inferno_bind_player` the tick after a logout. The teardown still runs it for a
  removal that had no phase (a lost link, the shutdown backstop), at most once per
  session.
- **The server closes the connection** after the LOGOUT_WITHREASON. It no longer
  waits for the client to hang up.
- **Shutdown** drains through the phase for up to 30 s. Then the old teardown takes
  anyone stuck.

## 5. Ours, 2026-12-09 (second pass)

| rule | state |
|---|---|
| plain logout, 5 s client window | matches |
| combat hold (engine, 16) | matches. Its line was type 0 and is now type 4. Its content timer is gone: `p_preventlogout` alone (real-client gate `lo_combat`) |
| Inferno pause request / pause / final-wave texts, varbit 1548 | match. Real-client gate `lo_pause_inf`: request, clear, pause, logout inside the arena, relog resumes the next wave |
| Inferno wave hold | `p_preventlogout` at "Wave completed!", 20 ticks. A pause that took arms none (2107, 2109, 2118) |
| Inferno mid-wave logout (second press, idle, lost link) | `[logout]` saves the wave for its repeat |
| Fight Caves pause | ported from the Inferno's mechanism. Real-client gate `lo_pause_fc` passes. Texts: the pause line is RuneLite's; the request line is the Inferno's |
| Fight Caves wave timer | WAS BROKEN (not a logout bug; the gate found it): the softtimer never cleared, so each wave restarted every 8 ticks, and one kill took wave 1 to 3. Fixed |
| Colosseum prompt | fixed (rewards line only after a wave; Yes does not teleport) |
| Colosseum wave hold | 14 ticks, unverified. The other wave-start refusal in the index, 3938 (normal world), could not be transcribed: the blob share was not mounted |
| idle logout | client-driven: 5 min of no mouse or keys (wall clock) sends IDLE, and the server answers `kicked` |
| six-hour limit | 33000 / 35000 / 35500 warnings, then a kick request from 36000 |
| no connection / silent / shutdown | LostCity's rules, in the phase; the clocks are revconfig `[logout]` (osrs243: 5 min each) |
| "wait a few moments" hold | Leagues task hold (see 4). Not in base content |

Open rows: `tools/porcelain_gate/shots/DEFECTS.tsv`, SERVER-LOGOUT-*.
