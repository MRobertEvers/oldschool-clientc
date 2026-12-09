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

**Fight Caves.** No recorded press inside the cave: 24 of the 29 fight-cave sessions
are cached and none has one. Our pause texts there are unrecorded.

## 4. Logouts the server starts (`reason=kicked`)

- **Idle:** `kicked` after about 500 ticks with no client input (many sessions,
  43xx-47xx). Older sessions show 2500-3000 ticks, which is RuneLite's logout-timer
  setting raising the client's own timeout. The CLIENT decides: after 15000 cycles
  of mouse and keyboard idle it opens its window and sends IDLE (deob
  client.java:9616). The server answers.
- **Six hours:** index 549, 1144, 1748 are kicked about 36000 ticks in, after
  "<col=7f007f>You will be logged out in approximately 30 / 10 / 5 minutes. Make sure
  you move to a safe area or log out now."

## 5. Ours, 2026-12-09

| rule | state |
|---|---|
| plain logout, 5 s client window | matches |
| combat hold (engine, 16) | matches; its line went out as type 0, now type 4 |
| Inferno pause request / pause / final wave texts and varbit 1548 | match |
| Inferno wave hold | was content `mes` (type 0) with its own told-timer; now `p_preventlogout` at "Wave completed!", 20 |
| Colosseum prompt | had the rewards line before any wave, and Yes teleported to the lobby; fixed |
| Colosseum wave hold | missing; added at wave start, 14 ticks (the Inferno's start-to-release length; unverified) |
| idle logout | WRONG: our client sends IDLE_TIMER at ~90 s without opening its window, the server ignores it and runs its own 500-tick clock, and sends `requested` |
| six-hour limit | missing |
| "wait a few moments" hold | missing; cause not yet known |
| Fight Caves pause texts | unrecorded |

Open rows: `tools/porcelain_gate/shots/DEFECTS.tsv`, SERVER-LOGOUT-*.
