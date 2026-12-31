# Script debugger (DAP) for ToriRS server scripts

Debug RuneScript on a live ToriRS server from VS Code without stopping the
server. A breakpoint halts **the script that hit it and the zones it is acting
in**. Every other zone keeps ticking, and every connected client keeps
receiving its frames. The frozen part of the world just looks idle.

Status (2026-12-10):

| part | state |
|---|---|
| VM breakpoints, step in/over/out, stop-on-entry, unhaltable runs (`ssvm_debug.c`) | done, `make -C src test-ss-vm` |
| halt registry: zone / instance / global holders (`torirs_server_debug_halt.c`) | done, `make -C src test-torirsserver-debug` |
| DAP wire: framing and JSON (`torirs_server_debug_json.c`) | done, same test |
| DAP server in the game server: threads, stack, variables, setVariable, scoped and conditional breakpoints, hit counts, logpoints, halt on error | done, `make -C src test-torirsserver-dap` |
| tick gates (npc phase, player phase, input, searches, pathing, combat, hits, ground objs, loc reverts) and the clock freeze | done, same test and the world self-test's halt stanza (§8) |
| VS Code: `torirs` debug type in `tools/vscode-runescript` | done (attach over TCP, optional token) |
| the game's Debug- rows for admins (`TORIRS_CONTROL_DEBUG_STATE` / `_REQ`) | done (§6) |
| locals by name (`script.dbg` sidecar) | done (§3.3), `make -C src test-ssc` |
| listener on Windows | done (Winsock) |

---

## 1. The model in one paragraph

A **halt is a suspend**. The VM already stops a script in the middle and
resumes it on a later tick (`p_delay`, `npc_delay`, `world_delay`). The same
pc, stacks, locals and string pool are still there on resume
(`docs/archive/2026-07/serverscript.md` § Suspension). A debugger halt is one more suspend
status, `SSVM_DEBUG_HALTED`, with a different wake-up: the debugger's
continue or step instead of a clock. Every C caller of a script already copes
with a script that returns before it finishes (`run_or_park` answers "ran or
parked"), so it copes with this one too. What makes it a *debugger* is the
other half. While a script is held, the **zones its entities stand in are
halted**: nothing in them takes a turn, and nothing outside them can reach in.

## 2. Threads

Every held script is a DAP **thread**. Several can be held at once, in the
same zone or in different ones. You switch between them in VS Code's
Call Stack view, like threads in a native debugger:

- **The thread id is `SSVM_DebugState.serial`.** It is assigned when the state
  first halts and kept until the state is released.
- **Step state is per script** (`state->dbg.step`). Stepping thread A runs
  only A, immediately, when you ask: the server does not wait for a tick. B
  stays where it is.
- **`continue` resumes the selected thread only** (`singleThread: true`).
  `continue` with no thread, or the "Continue all" action, resumes every
  held thread in creation order.
- **A thread name says whose script it is**, for example
  `[opnpc1,hans] · player Zezima @ 3222,3218,0` or `[ai_queue3,goblin] · npc #412 @ …`.
- **Parked scripts in a halted zone are threads too.** These are scripts
  waiting on `p_delay`, `npc_delay`, a pause button or `world_delay`. They are
  listed with `presentationHint: "label"` and are not runnable until the zone
  resumes, because their wake-up belongs to the tick. That is what
  "see all active triggers in halted zones" means: they appear as threads,
  and the not-yet-started work (queue entries, timers) appears as variables
  of the zone (§4).
- **Threads are the server's, not a client's.** With several debuggers
  attached (§5) every one of them is sent each `stopped`, `thread` and
  console line, whichever client's breakpoint stopped the script, and any of
  them may read, step or continue any thread. A client that attaches while
  scripts are held is sent a `stopped` for each at `configurationDone`.
- **A thread on a previous build says so.** After a script reload (§3.1) a
  held or parked script keeps running the table it started in. Its name ends
  `· generation N (previous build)`, and each of its frames on that table is
  named `[proc,x] (generation N, previous build)` with `presentationHint:
  "subtle"`: its line is that build's, and the file on disk may say
  something else now.

### 2.1 What can be held, and what cannot

Every script is held at a breakpoint except one started **from inside
another script's command**. The only one left is `[if_close]`, which
`if_close` and every interface replace (`if_opensub`, `p_opnpc`, ...) run
before the command returns -- as LostCity's do. A breakpoint there is
**counted, not honoured**: the debugger prints `breakpoint 3 hit 1 time(s)
where a script cannot be held (...)` to the Debug Console and the script runs
on. Holding it would leave the outer
script carrying on as if it had finished.

Everything else that used to be in that position was moved out of the
engine, so that the script runs on its own or as part of its caller:

| Was | Now |
|---|---|
| `[proc,player_attackrange]` asked by the engine's combat walker | content's `[apnpc2,_]` decides the reach with `p_aprange`; the walker is gone |
| `[proc,npc_check_notcombat]` / `_self` / `npc_set_attack_vars` asked before each npc swing | every `[ai_opplayer2]` opens with `~npc_swing_check` (LostCity npc_combat.rs2:63) |
| `[proc,interact_npc_claim]` / `interact_loc_claim` asked before every op | each clue target's own Talk-to / Search handler opens with `~trail_npc_claim` / `~trail_loc_claim` (tools/trail_claim_gates.py) |
| `[proc,sailing_attack_target]` asked by the Attack click | the Attack's `[label,player_combat_start_ap]` asks it |
| `[advancestat]`, `[proc,quest_progress_changed]` run inside `stat_add` / a varp write | the engine queue, next in the player's turn (LostCity's `processEngineQueue`) |
| `[proc,combat_player_hit_received]` and `[playerdeath]` inside `damage` | `~player_damage` / `~player_overhit` do the hit's consequences and `queue(player_death)` (LostCity `~damage_self`) |
| `[if_open,<iface>]` inside `if_opensub` | the opener calls `~if_opened(<iface>)`; an interface the engine mounts is reported through the engine queue |
| `[proc,sailing_deck_built]` and the owned-boat procs inside `vessel_furnish` | `~sailing_furnish` calls `vessel_furnish`, then `~sailing_deck_furnished` |
| `[proc,inv_full_message]` inside `inv_add` | the overflow goes on the floor at the player's feet, LostCity's `InvOps` INV_ADD |
| a message proc (`ToriRSServer_Say`) inside a command -- a bank move's "bank full", a top-level `trigger_decline`'s "Nothing interesting happens" | run when the outermost script returns, as a run of its own |

No engine code reads a value back from a script any more: the procs that
answered C (`ToriRSServer_ScriptsRunHookIntSv`) are called only by the
selftests, and a breakpoint in a proc run that way is counted the same way.

`trigger_decline` is decided after the script ends. A held trigger counts as
"ran" (as a suspended one does today), so the dispatcher does not try the
next rung.

## 3. Breakpoints, stack, variables

### 3.1 Breakpoints

`setBreakpoints` arrives with a local path. The server maps it to its scripts
in three steps:

1. **Normalise.** Take the path relative to the content root. The attach
   arguments `localRoot` / `remoteRoot` apply, otherwise it falls back to the
   longest common path suffix, which needs at least `scripts/<file>.rs2`.
2. **Find the scripts.** Every script whose `source_path` names that file.
   Aliases share one body, so they all get it.
3. **Arm.** `SSVM_DebugSetLineBreakpoints` for each script.

A line with no code moves to the next one that has some (`verified: true` with
the real `line`). A line past the end is `verified: false`.

**Several clients.** Each client's breakpoints are its own, and the set that
halts is their union: the VM keeps one breakpoint per instruction, so when two
clients' breakpoints land on one line every one of them has its say (each
condition and hit count is asked, each logpoint prints to the client that set
it) and the script stops if any says stop. A breakpoint keeps its id when a
client sets the same file's breakpoints again with that line still in.

**Only where the file matches the build.** `setBreakpoints` may carry
`source.checksums` entries with `algorithm: "ssc64"`: the 16-hex-digit hash
sscompile records for every file it compiles (`ssc_hash_bytes` with
`SSC_HASH_SEED`, src/serverscript/ssc_hash.h; the `unit` lines of the pack's
`pack.manifest`). The server loads those hashes with the scripts
(`SSVM_ProviderLoadManifest`: from `<pack>/pack.manifest`, or from the copy a
server cache stores in its `inputs` group). When the client sent a checksum
and none of its checksums is the running build's hash for that file, every
breakpoint in it is `verified: false` with the message *file changed since the
running build; binds after the next repack*, and none is armed. With no
checksum, or a pack that came without its manifest, a file binds as before.
The extension sends the hash of the file's bytes and, when they differ, of the
same bytes with CRLF made LF, so a Windows checkout matches a build made from
an LF one.

**After a script reload.** A reload (`ToriRSServer_ScriptsReload`, or the
server cache's reload) swaps the script table while held and parked scripts
go on running the old one; the same script id is another body there. So
breakpoints are armed per table (`SSVM_Breakpoints`, ssvm_debug.h): the old
table's set is kept as it was armed, for as long as any state runs that table,
and a frame is checked only against the set of the table it runs. A
breakpoint in an old set still stops only while a client holds its id. Every
client's breakpoints are then bound afresh against the new table, and the
server sends:

| event | to | body |
|---|---|---|
| `breakpoint` | the client that set it | `reason: "changed"`, `breakpoint: {id, verified, line, message}`, for each breakpoint whose verified state, line or message moved |
| `invalidated` | every client | `areas: ["stacks", "variables"]`, `threadId`, for each held or parked script thread |
| `torirs/scriptsReloaded` | every client | `fromGeneration`, `toGeneration`, `changedCount`, `changedScripts: [names]` (the first 64), `heldOnOld: [thread ids]` |
| `output` | every client | *scripts reloaded: generation 41 -> 42, 3 script(s) changed, 1 thread(s) still on generation 41; breakpoints re-bound* |

A generation is the pack's own (`generation` in sscompile's `pack.manifest`).
A server cache's stored manifest keeps none, so a table loaded from one is
numbered by the server: the table at open is 1, and each swap one more.

**Scopes.** A breakpoint can be limited to the scripts that run for one
entity or in one place. A scope is one or more clauses, joined by `&` or a
space, each `kind:value`:

| clause | the script's subject must be |
|---|---|
| `npc:hans` or `npc:3105` | an npc of that type (by name or id), primary or secondary |
| `npc:#12` | npc slot 12 |
| `player:Zezima` | that player (display name, any case) |
| `loc:bank_booth` or `loc:10583` | a loc of that type |
| `loc:3222,3218[,0]` | the loc on that tile |
| `zone:3222,3218[,0]` | any of its players, npcs or loc standing in that 8x8 zone |
| `instance:3222,3218` | any of them in the map instance holding that tile |

A **line breakpoint's condition** is a scope: right-click the dot, *Edit
Condition*, `player:bob`. A condition that is not a scope shows the dot
unverified with the reason, and never stops.

**Function breakpoints** (Run and Debug, *Breakpoints*, +) name a script
and, after `@`, a scope:

| name | halts at the first statement of |
|---|---|
| `opnpc1:hans` | `[opnpc1,hans]`, anywhere |
| `opnpc1,*@npc:hans` | any `[opnpc1]` for an npc of type `hans` |
| `*@npc:#412` | any script whose subject is npc slot 412 |
| `*@player:Zezima` | any script run for that player |
| `ai_*@zone:3222,3218,0` | any `[ai_*]` whose subject stands in that zone |
| `*@instance:3222,3218` | any script in that map instance |
| `oploc*@loc:1530` | loc triggers on loc type 1530 |

`[x,y]`, `x,y` and `x:y` are the same name. Function breakpoints are a host
predicate (`SSVM_Debug.host_should_halt`) asked at a script's entry, and
only while one is set.

**Hit counts.** *Edit Hit Count*: `3` stops on the third hit only, `>3`
after the third, `%3` on every third. Counts start again when the
breakpoints are set again.

**Logpoints.** *Add Logpoint*: the message goes to the Debug Console and
the script does not stop. `{$name}` (or `{$i0}`) is a local; `{last_int}`,
`{script}`, `{player}`, `{npc}` and `{loc}` are what they say; anything
else in braces is printed as written. A logpoint takes a condition and a
hit count too.

**Halt on error.** The *Script errors* exception filter (on by default)
makes an aborting script a stopped thread with `reason: "exception"`. Its
stack and variables can be read, `exceptionInfo` gives the message, and
`continue` delivers the abort exactly as it would have happened. A script
that cannot be held (§2.1) aborts as before, and the Debug Console counts
it.

### 3.2 Stack trace

`frames[0..fp)` are the callers and `state->script/pc` is the top frame. Each
frame reports `name` (`[proc,x]`), `source.path` (mapped back with the same
roots) and `line` (`SSVM_ScriptLineNumber`). Callers report the line of their
`gosub`.

### 3.3 Variables (scopes)

Each scope is listed with what it holds and whether you can set it.

**Locals**
- Contents: `$0..$n` int locals and `$s0..` string locals of the selected
  frame. Names come from the debug sidecar (below).
- Settable: yes.

**Implied**
- `active_player` / `.active_player`, `active_npc` / `.active_npc`,
  `active_loc`, `active_obj`
- `last_int`, `last_string`, `last_com`, `last_slot`, `last_item`,
  `last_useitem`, `last_useslot`, `last_targetslot`
- the pointer bits, the db cursor, the split page
- Settable: the `last_*` values are, and entities expand.

**Stack**
- Contents: the int and string operand stacks.
- Settable: yes.

**Player &lt;name&gt;**
- Contents: `coord`, `level`, run energy, stats, every non-zero **varp**
  (named from `pack/varp.alloc` when present), varbits of the varps shown,
  inventories, queues, timers, `delayed_until`.
- Settable: coord, varp, varbit, stat, energy.

**Npc #slot (type)**
- Contents: `coord`, hp, mode, target, `varn[0..95]`, queue, timer.
- Settable: coord, hp, varn.

**World**
- Contents: `vars[0..255]`, the tick, the world queue.
- Settable: vars.

**Zone x,y,level**
- Contents: every npc, player, obj and loc change in it, its queued engine
  triggers, the held and parked threads.
- Settable: expands only.

**Local names.** The compiled script carries slot counts, not names, so
`sscompile` writes a sidecar, `script.dbg`, beside `script.dat`: a header
line `torirs-script-dbg 1`, then one line per script,
`<id><TAB><int names, comma-separated><TAB><string names>`. The server
loads it when it is there, and a line whose counts do not match its script
is ignored. Locals show as `$count`, `$who`; without the sidecar as `$i0`,
`$s1`. Either spelling works in `setVariable` and `evaluate` (hover).

### 3.4 setVariable is a server write, not a memory poke

Writes to the **world** go through the same entry points scripts use, so
clients are told:

| variable | goes through |
|---|---|
| player coord | `ToriRSServer_WorldTeleport` (absolute PLAYER_INFO placement, rebuild if the scene origin moved, `LevelChanged` on a plane change) |
| varp | `ToriRSServer_WorldSetVarpOn` (transmits if the varp is transmitted) |
| varbit | `ToriRSServer_VarbitSetOn` |
| npc coord | `ToriRSServer_WorldNpcTeleport` |
| zone membership | not edited directly: `ZoneSync*` refiles on the next tick, which runs even while a zone is halted (§4) |

Writes to the **script** (locals, stacks, `last_int`) are plain stores: the
script reads them when it resumes.

## 4. Halting: zones, instances, the world

### 4.1 Holders

A zone is halted while **anything holds it**. There are four kinds of holder:

| holder | made by | holds |
|---|---|---|
| thread | a script halting | the zones of the state's primary and secondary player and npc, and of the loc or ground obj it is working on |
| pause | `torirs/pauseZone`, or the game's *Debug-pause* rows (§6) | that zone |
| instance | *pause instance* | every zone of the instance's map squares (`ToriRSServer_MapInstanceFind`) |
| world | *pause all* (DAP `pause` with no thread) | every zone |

The registry (`torirs_server_debug_halt.c`) keeps a refcount per zone index
and answers `TORIRSSERVER_DEBUG_HALTED(srv, x, z, level)`. With nothing held
that is one load and one compare. A thread's holds are recomputed after the
debugger moves one of its entities, new holds taken before old ones are let
go, so the area never blinks open.

**When something spans two zones, both halt.** A script with an npc in zone
A and a player in zone B holds both. The interaction between them survives:
neither side runs, so neither side can time out, walk off or lose its target.

### 4.2 What a halted zone means in the tick

| tick phase | in a halted zone | from outside, toward a halted zone |
|---|---|---|
| `phase_clients_in` | the player's queued input is **dropped**, not deferred, except the debugger's own rows (§6) | — |
| `phase_npcs` / `advance_npcs` | no resume, timer, queue, combat, mode, wander or step | npc steps into a halted zone are refused (it waits at the edge) |
| `phase_players` / `phase_player` | no resume, queue, timer, interaction, movement or combat | player steps into a halted zone are refused; an interaction whose target is halted is **held** (treated as a delay: no try, no give-up), so the op fires once the zone resumes |
| aggression, hunting (`nearest_victim`) | — | halted players are not candidates |
| fights (`npc_run_mode`, the Attack interaction, `CombatPlayerTick`, `CombatNpcTick`, npc-vs-npc) | — | a fight whose target is halted is **suspended**: no approach and no swing, and the target is kept, so it carries on when the zone resumes |
| script searches (`npc_huntall`, `npc_hunt`, `npc_findcat`, `npc_findallzone`, `npc_findall`, `npc_findnext`, `npc_find`, `npc_finduid`, `huntall`, `huntnext`, `p_finduid`, `loc_find`, `loc_findallzone`, `obj_find`) | — | halted entities, locs and piles are not found |
| hits (`ToriRSServer_CombatHitNpc`, `..HitPlayerFrom`: a swing in flight, poison, `npc_damage`, `damage`) | — | a hit aimed into a halted zone **waits**, and lands on the first tick its target resumes; one whose target died elsewhere or logged out is dropped |
| ground objs, loc reverts, delayed objs | a pile neither turns public nor despawns; a stump stays a stump; an arrow stays in the air | — |
| `phase_world` | respawns whose spawn tile is halted wait; under a **world** pause the world queue (`world_delay`) waits too; no map instance is released while anything at all is halted | — |
| `phase_zones` | **still runs**, so a debugger teleport refiles correctly | — |
| `phase_info`, `phase_clients_out` | **still run**: every client gets its PLAYER_INFO, NPC_INFO and zone updates, which hold no movement and so read as idle | — |
| logout / login | still run; a held thread whose player logs out is released and the Debug Console says so | — |

**The debugger itself is inside the halted area.** A step, a continue or a
forced trigger runs with `halt.driving` set, and `TORIRSSERVER_DEBUG_HIDDEN`
(the search, aggression and target gate) lets it see halted entities: the
script being debugged finds the npcs standing next to it. Only the tick is
kept out. Turn gates use `TORIRSSERVER_DEBUG_HALTED`, which ignores
`driving`.

**Tick clocks.** Most of the world's waits are absolute deadlines ("swing
again at tick 1203"). A zone halted for 300 ticks would otherwise resume
with every one of them overdue. So each tick a thing is held, every
deadline still ahead of it moves one tick later
(`ToriRSServer_DebugFreezeNpc` / `..Player` / `..Clock`): an npc's delay,
despawn, attack, roam, poison and death deadlines and its respawn; a
player's delay, run block, logout guard and timers (and with them what
`gettimer` reads); a ground pile's public, despawn and respawn ticks. A
deadline already behind is a sentinel or spent, and stays. Countdowns
(queues, `frozen_ticks`, loc reverts) need nothing: the phase that counts
them did not run. A value the debugger sets while the zone is held (a
`p_delay` run by a step) is frozen from then on, as if no time passed for
the entity, which is what it saw.

## 5. Transport and security

- **The DAP listener is off unless asked for.** `--debug-port N` (or
  `TORIRSSERVER_DEBUG_PORT`) opens it on **127.0.0.1**, on Linux, macOS
  and Windows. On the deployed NUC, reach it through an SSH tunnel; it is
  never bound publicly.
- **A token, optionally.** `--debug-token T` (or
  `TORIRSSERVER_DEBUG_TOKEN`): a client must give `"token": "T"` in
  `attach` before anything but `initialize` is answered, and a wrong one is
  answered and disconnected. Loopback keeps other machines out; the token
  keeps out the other accounts on the same one. The extension passes
  `token` from `launch.json`, or from `TORIRSSERVER_DEBUG_TOKEN` in VS
  Code's environment.
- **Up to four clients at once** (two VS Code windows, VS Code and the
  editor's web relay). Each passes the token on its own, and has its own
  breakpoints, function breakpoints, exception filter, `localRoot` /
  `remoteRoot` and message sequence; a fifth connection waits in the listen
  backlog until one leaves. Threads, pauses and the game's breaks are the
  server's: every client is told of every stop and may drive any thread
  (§2).
- **A client leaving takes only its own.** A `disconnect`, or a dropped link
  (closed, or a frame that makes no sense), removes that client's
  breakpoints and filter and re-arms the rest. Held scripts run on only when
  it was the last attached client; while another is attached every thread
  stays as it is, including one that only the leaving client's breakpoint
  stopped (another client continues it). The game's Debug-break rows stay
  either way.
- **Pumping.** The sockets are pumped from the host loop every iteration, not
  once per tick, so a step answers in milliseconds. Requests are handled
  between ticks, never inside one, each client's in turn on the one thread,
  so a step never runs in the middle of another script's command or another
  client's request.
- **What the extension relays.** VS Code's `torirs` session goes through a
  small relay in the extension (`TorirsAdapter`), which adds each file's
  `ssc64` checksums to `setBreakpoints` and passes everything else through;
  a `torirs/scriptsReloaded` event shows in the status bar as *scripts
  reloaded: generation N, M changed, K threads still on the previous build*.
  Not exercised in VS Code itself by the tests: `test-torirsserver-dap`
  drives the server's side of the wire.

## 6. The game's Debug- rows

A server with a debugger open tells every player who may use it
(`ToriRSServer_PlayerMayCheat`: an admin account, staff level 2, or anyone
on a server that checks no passwords) what is halted around them, with a
control frame, `TORIRS_CONTROL_DEBUG_STATE` (`u32 flags, u32 n, n x u32
zone`, a 13 x 13 zone view on all levels; sent on change). From the first
one the client's **opened** menu carries these rows; the hover line and a
left click's default never do, so a click cannot pause the world:

| on | rows |
|---|---|
| npc | *Debug-break &lt;name&gt;*, and *Debug-pause &lt;name&gt;* (its zone) or *Debug-resume &lt;name&gt;* when it is halted |
| player | the same, for the player |
| loc | *Debug-break &lt;name&gt;* |
| ground | *Debug-pause zone* and *Debug-pause instance*, or *Debug-resume here* when it is halted; *Debug-pause world* or *Debug-resume world* |

Rows are offered for the first three entities under the cursor. Each sends
`TORIRS_CONTROL_DEBUG_REQ` (`u32 action, i32 a, b, c`; the actions are in
`net/torirs_control.h`). An npc or a player is named as the client knows it:
an npc by its npc-info index, which the server maps per player
(`ToriRSServer_SlotMapWorld`), a player by its player-info index (pid + 1).
The server translates both when the request arrives.

The state is sent when it changes, and again whenever a client connection
takes the player (a login or a reconnect,
`ToriRSServer_DebugPlayerConnected`); the client forgets it when its session
ends (`App_ScriptDebugReset`), so a client that reconnects, or logs in to a
server with no debugger, never shows rows from the last one. The server reads it even from a player standing in
a halted zone, checks the player may, applies it between ticks, and answers
with a game message, which also goes to VS Code's Debug Console:

- **Debug-break** toggles an in-game break: each script that STARTS for
  that npc, player or loc (tile and type) stops at its entry. The procs it
  calls and the labels it jumps to are that script going on, so one
  Continue runs it to its end (`SSVM_DebugState.at_start`). These belong to
  the game, not to VS Code: they survive VS Code detaching, and a script
  they stop with no VS Code attached is let go with *Debug-resume*.
- **Debug-pause** adds a zone, instance or world pause (a thread VS Code
  shows).
- **Debug-resume here** lets go of everything stopped on that tile: its
  zone pause, the instance and world pauses over it, and every script held
  there (each runs on; one that meets another breakpoint stops again).

Client: `src/app/app_script_debug.c`; server:
`ToriRSServer_DebugGameRequest` and the game half of
`ToriRSServer_DebugPump`.

## 7. VS Code

`tools/vscode-runescript` gains a `torirs` debug type:

```jsonc
// .vscode/launch.json
{
  "type": "torirs",
  "request": "attach",
  "name": "ToriRS server",
  "host": "127.0.0.1",
  "port": 43600,
  "localRoot": "${workspaceFolder}/osrs239-content",
  "remoteRoot": "/Users/<you>/…/OSRS-Content/osrs239-content",
  "token": "${env:TORIRSSERVER_DEBUG_TOKEN}"   // only for a server started with one
}
```

The extension does no protocol work. It returns
`new vscode.DebugAdapterServer(port, host)`, so VS Code talks DAP straight to
the server. `contributes.breakpoints` enables the gutter on `runescript`
files. With no `launch.json`, F5 in a `.rs2` file attaches to
127.0.0.1:43600 with `localRoot` = the workspace folder.

`remoteRoot` may be left out. Each script's `source_path` is the absolute
path on the machine that compiled the pack, and without a `remoteRoot` the
server matches a local file to it by the longest shared path suffix (two
components at least: `quest_x/quest_x.rs2`).

To use it:

1. Start the server with `--debug-port 43600` (or
   `TORIRSSERVER_DEBUG_PORT=43600`). It prints `script debugger (DAP) on
   127.0.0.1:43600`.
2. Install the extension (`tools/vscode-runescript/scripts/build.sh`, then
   `install.sh`), open the content tree, and press F5.
3. Set breakpoints in the gutter. A script that hits one becomes a thread in
   the Call Stack view, and its players' and npcs' zones stop. Several can be
   halted at once: select one in Call Stack to inspect it, step it, or
   continue it. The others stay where they are.
4. Use the command palette's **ToriRS Debug** commands:
   - **Pause Zone…**, **Resume Zone…** and **Pause Instance…** take `x z
     [level]` or a player's name.
   - **Pause World** halts every zone. The pause toolbar button does the same.
   - **Run Trigger…** starts a script by name, optionally as a player and
     with an npc slot, stopped on its first line or run to a breakpoint
     (`torirs/runTrigger` with `stopOnEntry`).
   - **Debug This Script…** and **Run This Script…** do what the links in
     §7.1 do, for the script the cursor is in.

   A pause is a thread too. Its *Entities* scope lists the players and npcs
   inside, with each one's in-flight trigger.
5. Or click **Run** or **Debug** above a script's header (§7.1).

### 7.1 Run | Debug above each script

Every `[trigger,subject]` header in a `.rs2` file carries two links, the way
a test runner puts them above a test:

- **Run** starts the script with nothing able to stop it: breakpoints, steps
  and halt on error all pass it by (`noStop`, `SSVM_DebugState.run_only`). An
  error aborts it as it would in the world.
- **Debug** starts it under the debugger, stopped on its first line
  (`runescript.debug.stopOnEntry`; off, it runs to the first breakpoint).

Either attaches first if no `torirs` session is open (the workspace's first
`torirs` launch configuration, else 127.0.0.1:43600). It then asks for what
the trigger needs, from pickers that `torirs/candidates` fills with what is
in the world now, nearest first, already filtered by the header's subject:

| trigger | asks for |
| --- | --- |
| `opnpcN`, `apnpcN`, `opnpct` | the player who clicks, then a matching npc |
| `oplocN`, `aplocN` | the player, then a matching loc within 24 tiles |
| `opobjN`, `apobjN` | the player, then a matching ground item |
| `opplayerN`, `applayerN` | the player, then the other player |
| `...u` (use-on) | the same, then the backpack item used (`last_useitem`) |
| `opheldN`, `opheldu`, `inv_buttonN` | the player, then the backpack item |
| `ai_opnpcN`, `ai_queueN`, `ai_spawn`, other `ai_` | a matching npc |
| `ai_oplocN`, `ai_opobjN` | the npc, then a loc or ground item around it |
| `ai_opplayerN` | the npc, then the player |
| `proc`, `label`, `debugproc` | optional player and npc, then each argument |
| `queue`, `timer`, `softtimer` | the player, then each argument |
| anything else | the player |

A picker with one row is not shown: one player logged in and one Hans in the
world means Debug on `[opnpc1,hans]` is a single click. Each argument is an
input box titled with its type and name. Its value is a number, `true` or
`false`, a coord as `x z [level]` or `0_50_50_22_18`, or a config symbol for
the typed kinds (`npc`, `obj`, `loc`, `seq`, `inv`, `stat`, `enum`, ...).
The server parses it and refuses a bad one with the reason. The choices and
values are remembered per script: the last pick sits on top of its picker,
and the last values fill the boxes.

A run as a player does what that player's click would. It closes their
open dialogue first, which ends a script parked on its continue. If the
player is in a `p_delay`, the server refuses with the ticks left, and the
extension waits them out and tries again (a click is latched the same way).
A player whose waiting script the debugger holds is refused. A script that
suspends while another already waits on the same player or npc is reported
as *dropped*, naming the other.

The two requests behind it:

- `torirs/candidates` takes `kind` (`player`, `npc`, `loc`, `obj`, `held`),
  `subject` (`_` any, `_category`, or a type symbol), and `near` (a
  player's name) or `x`/`z`/`level`, with `limit` and `radius`. It answers
  `items[]`, each with a `label`, a `detail` (symbol, tile, distance) and
  what to send back. That is `player`, `npc` (slot, plus `at` {x, z,
  level}), `obj` (ground slot, with `count`), `held` (backpack slot) or
  `loc` {x, z, level, id}.
- `torirs/runTrigger` takes `script`, `player`, `player2`, `npc`, `loc`,
  `obj`, `held` (last_slot/last_item), `useHeld`
  (last_useslot/last_useitem), `args` [{type, value}], and `stopOnEntry`
  or `noStop`. It answers `outcome`: `finished`, `waiting`, `held`,
  `aborted` or `dropped` (with `why`).

Debugger-caused changes (a teleport, a varp) reach clients at the next tick's
flush, which with the debugger attached is at most one tick later.

## 8. What is built, and how it is tested

Built:

- the VM layer (`ssvm_debug.c`): line breakpoints, steps, halt on error,
  and the host hooks for function breakpoints and conditions;
- the halt registry, its zone, instance and world holders, and the DAP
  JSON reader and writer;
- the DAP server: `initialize`, `attach` (with the token, §5),
  `setBreakpoints` (conditions, hit counts, logpoints),
  `setFunctionBreakpoints` (scopes), `setExceptionBreakpoints`,
  `exceptionInfo`, `threads`, `stackTrace`, `scopes`, `variables`,
  `setVariable`, `evaluate`, `continue`, `next`, `stepIn`, `stepOut`,
  `pause`, `disconnect`, and `torirs/pauseZone`, `torirs/resumeZone`,
  `torirs/pauseInstance`, `torirs/pauseWorld`, `torirs/runTrigger`,
  `torirs/candidates`;
- local names (`script.dbg`, §3.3);
- every gate in §4.2, the clock freeze, and waiting hits;
- the game's Debug- rows (§6);
- the VS Code `torirs` debug type and its commands (§7), and the Run |
  Debug links with their pickers (§7.1);
- the listener on Windows (Winsock) as well as POSIX.

Tests:

- `make -C src test-ss-vm`: the VM layer, halt on error included;
- `make -C src test-ssc`: the compiler, `script.dbg` included;
- `make -C src test-torirsserver-debug`: the registry and the JSON;
- `make -C src test-torirsserver-dap`: the adapter over its real socket,
  with a fixture compiled by `sscompile` and no cache: breakpoints by file
  and line, two scripts halted and stepped independently, locals by name,
  halt on error, conditions, hit counts, logpoints, scoped function
  breakpoints, zone and world pauses, waiting hits, the game's Debug- rows,
  the clock freeze, release on disconnect, and the token; two clients at
  once (both told of a stop, a thread kept held when one leaves, one
  client's breakpoints gone with its link, the last one releasing), the
  token asked of each client, checksums that match and that do not, and a
  reload under a held thread (the three events, the generations, the old
  frame labelled, stopping at its own breakpoint and not at one armed for
  the new table);
- the world self-test's halt stanza (`TORIRSSERVER_SELFTEST_DEBUG_HALT_ONLY=1
  torirsserver --selftest`, and in the full run): a real npc and player in
  a held zone, with a cache and server pack.

Known limits:

- `[if_close]`, run inside the command that closed the interface, cannot be
  held (§2.1); a breakpoint there is counted in the Debug Console;
- the Debug- rows are offered for the first three entities under the
  cursor, and in-game breaks are at most 32;
- a client's halted-zone view covers 13 x 13 zones around the player.

## 9. What a held or parked script names, across a free, a logout and a reload

A script that waits keeps handles, not entities, and every handle is a slot
something else can take while it waits. So (`torirs_server_scripts.c`,
"The identity of what a suspended script holds"):

- **Entities are checked when it runs again.** When a state suspends (a
  delay, a dialogue, the world queue, or a halt) it stamps which life of each
  entity it holds: the npc slot's `generation`, the player's
  `login_generation`, and its loc by tile, level, shape and type, never by
  scene slot. Before it runs again a handle whose slot now holds another life
  names nothing, as an empty slot does, and a loc is looked up again by its
  key (a square rebuilt under it answers the same loc or none). The debugger
  reads a held state the same way: `ToriRSServer_ScriptStateNpcSlot`,
  `ToriRSServer_ScriptStatePlayer`, `ToriRSServer_ScriptStateLoc`.
- **Freeing an npc ends what runs on it.** `ToriRSServer_WorldNpcFree`
  releases the npc's own parked script (`ToriRSServer_ScriptsNpcFreed`). A
  thread the debugger holds on that npc is marked **subject removed**
  (`ToriRSServer_ScriptsSubjectRemoved`, `SSVM_DebugState.subject_removed`):
  its stack and variables stay readable, its name says so, a step is refused
  with the reason, and Continue ends it with an abort carrying that reason,
  delivered the way a held error is.
- **A logout releases that login's held threads** in the world's own logout
  path (`ToriRSServer_DebugPlayerGone`), with or without a DAP client: an
  in-game Debug-break holds threads with no VS Code attached.
- **A frame keeps its script table.** A state resolves every gosub and jump in
  the table it started under (`SSVM_State.provider`), so a caller held across a
  reload never calls a callee whose signature changed. A retired table lives
  while any state started under it lives; the list of retired tables grows,
  so a forgotten held thread never makes a reload fail
  (`ToriRSServer_ScriptsRetiredCount`, `ToriRSServer_ScriptsRetiredPins`).

`make -C src test-torirsserver-dap` covers each of these.

## 10. The debugger and the map editor: repack on launch, debug state, frozen zones

The design's step 4 ("Debugger integration"). The game server's control link
(torirs_server_control.h) is at **version 3**: an editor whose HELLO says 3
gets the frames below; an older one gets none of them, and is never asked a
question it cannot answer.

### 10.1 Repack on launch

A debugger `launch` or `attach` brings the scripts up to date **before the
session runs**. The debugger never compiles; the editor server does, through
its Submit queue, so there is one build queue and one set of script ids.

```
VS Code (extension relay)      game server (DAP + control link)        editor server (torirsmaped)
  save dirty .rs2 buffers
  initialize ------------------> answered
  attach/launch {repack} ------> `initialized` event at once (attach first)
                                 CTL_FACT_REPACK_REQ {request, scope, why} --> Submit queued, origin debugger
  setBreakpoints (+ssc64) -----> a file newer than the build: unverified,   (waits behind a running Submit,
                                 "binds after the next repack"               joins a waiting one, is owed its
  configurationDone -----------> answered                                    scripts if a full job absorbs it)
                                                                             build, then CTL_RELOAD
                                 swap at a tick boundary <------------------
  <- breakpoint / invalidated /  (§3.1 events, to every client)
     torirs/scriptsReloaded
                                 CTL_REPACK_DONE {request, outcome, <------- the job that carries it ends
                                   generation, message, rows}
  <- attach/launch response, body.repack {outcome, generation, message, diagnostics | pending}
```

The server speaks first on this link only here: CTL_FACT_REPACK_REQ is a fact
the editor answers with CTL_REPACK_DONE.

**The direct route, as the design draws it** (since sessions, docs/MAPED_SESSIONS.md):
when the attach configuration names no port, the extension finds the editor
session whose `content_root` holds the workspace in `build/sessions/*/session.json`
and takes the debugger's host, port and token from it. When that file also
names an editor server that answers (`ports.maped`), the repack is asked of the
editor server itself (tools/vscode-runescript/maped_client.js):

```
VS Code (extension)               game server (DAP)                editor server (torirsmaped, ports.maped)
  save dirty .rs2 buffers
  attach/launch {repack: false} -> attached, nothing relayed
                                                                    <- HELLO, then SUBMIT {scripts (or everything),
                                                                       origin debugger, nonce}: the same queue, the
                                                                       same job a window's Submit would be
  setBreakpoints ...  ---------->
                                  <- CTL_RELOAD (the job's reload)
  <- breakpoint / invalidated / torirs/scriptsReloaded
                                                                    FACT_SUBMIT ... done {outcome, generation,
                                                                    message, rows} -> the extension follows its job
                                                                    (superseded_by; the scripts-only follow-up a
                                                                    wider job owes it)
  <- attach/launch response, held until then, with body.repack as the table below
```

The attach response is held until the job ends, and `body.repack` carries the
outcome exactly as the relay's does (`applied`, `nothingToDo`, `failed` with
`diagnostics` from the job's `file:line:` rows, `handedBack` with `pending`,
`restartNeeded`, `cancelled`), so the same refusals and choices follow. An
editor server that cannot be reached or closes first is `editorGone`. With no
session file (or one whose editor server does not answer) the game server's
relay below stays the route. The maped wire is loopback only and carries no
token: the session's debug token guards the DAP port, which is what reaches
scripts; an editor server port is no new way into them. `node
tools/vscode-runescript/test_maped_client.js [<ports.maped>]` checks the client
(and, given a port, a real Submit from the debugger on a running session).

| `body.repack.outcome` | when | the launch |
|---|---|---|
| `applied` | the Submit applied live (or by a restart it was allowed) | starts on the new generation |
| `nothingToDo` | no script differs from what runs | starts |
| `failed` | a compile or build error; `diagnostics: [{file, line, message}]` | **refused**: the error response says why; each diagnostic is also a `stderr` output line. The extension puts them in the Problems panel and offers **Open file** (the first, at its line) and **Debug the previous build** (the same launch with `"repack": false`): the design's choice, never a silent start on stale scripts |
| `handedBack` | other edits are saved but not submitted; `pending: [rows]` | **refused**, naming them; the extension offers **Submit everything** (`"repack": "everything"`) and **Debug without repacking** (`"repack": false`). The design's third choice, Scripts only, is not offered: a scripts-only build cannot leave the saved map and record edits out yet (it rebuilds the pair from the tree) |
| `restartNeeded`, `cancelled` | a full Submit the world takes only at boot; cancelled in the editor | refused, with the sentence |
| `noEditor` | no version-3 editor on the control link (a plain `torirsserver --debug-port`) | starts at once; the Debug Console says nothing was repacked |
| `editorGone` | the editor's link closed before the answer | starts on the scripts as built, said so |
| `off` | `"repack": false` in launch.json | starts at once, said so |

A client that disconnects while its repack runs leaves the Submit to finish;
its answer finds nobody waiting and is dropped. Every window hears the request
("Scripts repack requested by the debugger") and its end in the Live log.

### 10.2 What the editor knows: CTL_FACT_DEBUG_STATE

Sent to every version-3 editor when it changes (checked once a tick) while a
debugger listens: DAP clients attached, the generation scripts start in, the
retired tables still run, every held or parked thread (id, flags parked / old
generation / subject removed / pause, its generation, name, file, line, tile),
the halted zones (`-1,-1,-1`: the whole world), and the waiting changes (what,
tile, age in ticks). torirsmaped relays the payload to windows as
FACT_LIVE_DEBUG (182) and narrates it in the Live log: *debugger: attached (1
client(s)); scripts generation 7*, *debugger: 2 thread(s) held or paused, 1
zone(s) halted*, *debugger: 1 change(s) waiting on the debugger (halted zones);
they apply when it lets go, or with Apply now*.

From a window, REQ_LIVE_DEBUG (63) goes on as **CTL_DEBUG_REQ** (the Debug-
rows' actions with an npc by world slot, a player by pid; a loc's level in bits
16..17 of `b`) or **CTL_APPLY_PENDING** (scope all, the zone of a tile, or a
square). Pauses the editor makes belong to the game side and outlive the last
DAP client, as the in-game rows' do.

### 10.3 A reload while scripts are held

| arrives while held | what happens |
|---|---|
| script table | swapped at the tick boundary; held and parked frames run the table they started in (it stays pinned, §9) and are labelled `(generation N, previous build)`; new runs use the new table; `invalidated` per held thread, `torirs/scriptsReloaded` to every client |
| breakpoints | re-bound against the new table; a file whose checksum no longer matches is unverified until its client sends the new checksum, which the extension's relay does by itself on `torirs/scriptsReloaded`; an old frame stops only at its own table's set. Retired sets are kept for as long as a state runs their table: the list grows (no cap of 17 any more), so a pinned set is never dropped |
| loc, npc and obj definitions | applied (one table for the world) |
| a spawn removed, added or moved, a ground-obj spawn | **waits** when its tile (or, removed, its npc's tile) is in a halted zone; a removal and an addition of one npc type in one reload (a move) wait and apply together |
| a map square | **waits** while any of its 64 zones on any level is halted; its clients' archives are invalidated at once, its REBUILD is sent when it applies |
| the hold lets go | at the next tick boundary (first thing, after the control link's own requests) the waiting changes of zones nobody holds apply, read from the pair running then (the set names keys, so three Submits leave one entry) |
| Apply now (CTL_APPLY_PENDING) | applies them under the halt; a removed npc a held thread works on marks it *subject removed* (§9): stack readable, step refused, Continue ends it |
| a script file deleted | its script's id is retired; a thread paused in it runs on in its retired table to its end; a new run of it is refused |
| a player logs out | its held threads are released (§9) |
| the last DAP client leaves | held threads run on; in-game and editor pauses stay |

The waiting set holds at most 512 changes; past that the oldest applies under
the halt, with a log line, rather than being lost. Not covered yet: the
older tree-lane reload (script packs, not a server cache) applies squares and
spawns at once; a removal waiting while a later Submit brings the spawn back
leaves both (the waiting npc and the new one) until the zone resumes.

Tests: `make -C src test-torirsserver-dap` drives all of the above with a fake
editor on the control link (repack applied, failed, handed back, everything,
nothing to do, editor gone, no editor; the debug state; two clients told of
the reload; a Submit while stepping; a spawn removed under a held npc, applied
now and on resume; a script file deleted under a paused thread).
