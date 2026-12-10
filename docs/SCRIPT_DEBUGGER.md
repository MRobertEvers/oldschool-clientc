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
| DAP server in the game server, threads/stack/variables/setVariable | first slice, see §8 |
| tick gates (npc phase, player phase, input, searches, pathing, combat) | first slice, see §8 |
| VS Code: `torirs` debug type in `tools/vscode-runescript` | done (attach over TCP) |
| client menu rows + control escape for admins | designed (§6), not built |
| locals by name (compiler debug sidecar) | designed (§3.3), not built |

---

## 1. The model in one paragraph

A **halt is a suspend**. The VM already stops a script in the middle and
resumes it on a later tick (`p_delay`, `npc_delay`, `world_delay`). The same
pc, stacks, locals and string pool are still there on resume
(`docs/serverscript.md` § Suspension). A debugger halt is one more suspend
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

### 2.1 What can be held, and what cannot

A script whose answer C reads **the moment SSVM_Execute returns** cannot be
parked:

- `ToriRSServer_ScriptsRunHookIntSv`: a proc returning a value to C;
- the claim seam: `true` means "I handled it";
- any script started from inside another script's command
  (`g_script_depth > 1`).

These run with `state->dbg.unhaltable = 1`. A breakpoint in one is **counted,
not honoured**: the debugger prints `breakpoint 3 hit in [proc,combat_defend_anim]
(a value proc C is waiting on — not held)` to the Debug Console and the script
runs on. Holding one would mean C carrying on with a made-up answer. That is
the silent wrong result the project rules forbid.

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

The client can also set **scoped breakpoints** through `setFunctionBreakpoints`.
The breakpoint `name` is a filter, `trigger:subject@scope`:

| name | halts |
|---|---|
| `opnpc1:hans` | the first statement of `[opnpc1,hans]`, any zone |
| `*@npc:412` | any script whose subject is npc slot 412, anywhere |
| `*@player:Zezima` | any script run for that player |
| `ai_*@zone:3222,3218,0` | any `[ai_*]` script whose subject stands in that zone |
| `*@instance:7` | any script in map instance 7 |
| `oploc*@loc:1530` | loc triggers on loc type 1530 |

Function breakpoints become a host predicate (`SSVM_Debug.host_should_halt`)
checked at statement starts. The predicate only runs while one is set, so it
costs nothing otherwise.

**Halt on error.** The `scriptErrors` exception filter makes an aborting
script a stopped thread with `reason: "exception"`. You can read its stack and
variables. `continue` releases it, exactly as the abort would have.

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

**Local names.** The compiled script carries slot counts, not names. The
compiler has the names (`SSC_Build.locals`, `ssc_compile.c:42`). The plan is
for it to write a sidecar `script.dbg` beside `script.dat`: one line per
script, `id<TAB>name<TAB>i:0:$count,i:1:$total,s:0:$label`. The server loads
it when it is there. Until then locals show as `$i0`, `$s0`, which is honest
and still editable.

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
| thread | a script halting | the zones of every live active entity of the state: primary and secondary player, npc, loc, obj |
| pause | DAP `pause` on a zone, or the client's *Debug: pause zone* row | that zone |
| instance | *pause instance* | every zone of the instance's map squares (`ToriRSServer_MapInstanceFind`) |
| world | *pause all* (DAP `pause` with no thread) | every zone |

The registry (`torirs_server_debug_halt.c`) keeps a refcount per zone index
and answers `ToriRSServer_DebugHalted(srv, x, z, level)`. With nothing held
that is one load and one compare.

**When something spans two zones, both halt.** A script with an npc in zone
A and a player in zone B holds both. The interaction between them survives:
neither side runs, so neither side can time out, walk off or lose its target.

### 4.2 What a halted zone means in the tick

| tick phase | in a halted zone | from outside, toward a halted zone |
|---|---|---|
| `phase_clients_in` | the player's queued input is **dropped**, not deferred | — |
| `phase_npcs` / `advance_npcs` | no resume, timer, queue, combat, mode, wander or step | npc steps into a halted zone are refused (it waits at the edge) |
| `phase_players` / `phase_player` | no resume, queue, timer, interaction, movement or combat | player steps into a halted zone are refused; an interaction whose target is halted is cancelled |
| aggression, hunting (`maybe_aggress`, `nearest_victim`) | — | halted players are not candidates |
| combat target checks (`npc_mode_target_valid`, player combat) | — | a halted target ends the fight |
| script searches (`npc_huntall`, `npc_find*`, `huntall`, `p_finduid`, `obj_find`, `loc_find*`) | — | halted entities are not found |
| `phase_world` | world-queue states whose subject is halted stay queued; respawns in halted zones wait | — |
| `phase_zones` | **still runs**, so a debugger teleport refiles correctly | — |
| `phase_info`, `phase_clients_out` | **still run**: every client gets its PLAYER_INFO, NPC_INFO and zone updates, which hold no movement and so read as idle | — |
| logout / login | still run; a held thread whose player logs out is released and the Debug Console says so | — |

**Tick clocks.** Absolute-tick deadlines (`delayed_until`, attack clocks,
timer clocks) would all fall due the moment a zone resumes. When the last
holder lets go, every entity in the zone has its deadlines shifted by the
number of ticks it was halted (`ToriRSServer_DebugShiftClocks`). Per-tick
countdowns (queue delays) need nothing, because they only count while their
phase runs.

## 5. Transport and security

- **The DAP listener is off unless asked for.** `--debug-port N` (or
  `TORIRSSERVER_DEBUG_PORT`) opens it on **127.0.0.1**. On the deployed NUC,
  reach it through an SSH tunnel; it is never bound publicly.
- **One client at a time.** VS Code's debug session is the one client.
- **Pumping.** The socket is pumped from the host loop every iteration, not
  once per tick, so a step answers in milliseconds. Requests are handled
  between ticks, never inside one, so a step never runs in the middle of
  another script's command.
- **Gate builds.** With `--gate` the first request must be `attach` carrying
  a gate ticket of a staff login (`login_is_staff`), the same rule as the
  control link's HELLO.

## 6. Client menu rows (designed, not built)

Rows appear only when `staff_mod_level >= 2`, and only with *Debug rows*
turned on in the plugin preferences. They live in the client action band
(`UITREE_MINIMENU_ACTION_CLIENT_BASE + 8..`), so they are never a left-click
default:

| on | rows |
|---|---|
| npc | *Debug: break on this npc*, *Debug: pause npc's zone*, *Debug: inspect* |
| player | *Debug: break on this player*, *Debug: pause zone* |
| loc / obj | *Debug: break on this loc*, *Debug: pause zone* |
| ground | *Debug: pause zone / instance / world*, *Debug: resume zone* |

A chosen row sends a new **control escape** type, `TORIRS_CONTROL_DEBUG_REQ`
(client to server, at most 64 bytes):
`u8 verb, u8 kind, u16 id/slot, u32 coord`.

- **The server checks `ToriRSServer_PlayerMayCheat` on that path.** Today the
  escape has no staff check at all, so this is new.
- **It never acts on its own.** It forwards the verb to the attached DAP
  session as a function breakpoint or a pause. VS Code then shows the thread
  or the zone.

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
  "remoteRoot": "/Users/<you>/…/OSRS-Content/osrs239-content"
}
```

The extension does no protocol work. It returns
`new vscode.DebugAdapterServer(port, host)`, so VS Code talks DAP straight to
the server. `contributes.breakpoints` enables the gutter on `runescript`
files.

## 8. What the first slice does and does not do yet

The first slice does:

- the VM layer and its tests;
- the halt registry, its zone, instance and world holders, and its tests;
- the DAP server with `initialize`, `attach`, `setBreakpoints`,
  `setFunctionBreakpoints` (`trigger:subject` only), `threads`, `stackTrace`,
  `scopes`, `variables` (Locals, Implied, Stack, Player, Npc, World),
  `setVariable` (locals, stack, `last_int`, varp, player coord, npc coord),
  `continue`, `next`, `stepIn`, `stepOut`, `pause` (whole world),
  `disconnect` (releases everything), and the custom requests `torirs/pauseZone`,
  `torirs/resumeZone`, `torirs/pauseInstance` and `torirs/runTrigger`
  (stop-on-entry);
- the tick gates for npc and player turns, input, npc and player steps, and
  the npc and player searches;
- a self-test section that halts a zone and checks an npc in it does not
  move while one outside does.

Not yet:

- client menu rows (§6);
- the local-name sidecar (§3.3);
- `@npc:`, `@zone:` and `@instance:` scopes on function breakpoints;
- the clock shift (§4.2);
- `obj_find` / `loc_find*` filtering;
- halt-on-error;
- the gate-ticket check on `attach`. **Until it lands, `--debug-port` must
  stay on loopback.**
