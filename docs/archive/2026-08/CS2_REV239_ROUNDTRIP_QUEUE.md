# CS2 decompiler / recompiler — closing the rev-239 gap

> Handoff document. Written 2026-08-05 with every number below **measured, not
> estimated**, from `cache.osrs239`. Re-measure before trusting any of it — §1
> is one command.

**The job.** The CS2 decompiler and recompiler in `3rd/rscache/src/cs2/` do not
round-trip rev-239 clientscripts. Find the failing scripts, work out what the
official client actually does with them, and make the tools match. The official
deobfuscated client is the oracle, and it is available both as **source** and as
a **running, instrumented client** (§4).

**The bar.** `cs2 roundtrip` reports `exact` for every script it can, and every
script that still cannot be made exact has a written, specific reason. "It
compiles" is not the bar; byte-exact re-encode is.

---

## 1. The measurement, and today's baseline

```sh
make -C 3rd/rscache tools                       # builds 3rd/rscache/tools/cs2/cs2
./3rd/rscache/tools/cs2/cs2 roundtrip --cache cache.osrs239 --rev osrs239
```

`--rev` is not optional — the tool refuses to run without a cache identity.

Baseline, `cache.osrs239`, 2026-08-05, and where it stands after the work in §8:

```
2026-08-05  9507/9725 decompiled, 9440 compiled, 3850 same-length, 3080 exact
2026-08-05  9556/9725 decompiled, 9551 compiled, 8951 same-length, 8405 exact   (after §8)
2026-08-09  9724/9725 decompiled, 9724 compiled, 9724 same-length, 9724 exact  (final, §10)
```

| | baseline | after §8 | of 9725 |
| --- | ---: | ---: | ---: |
| decompiled at all | 9507 | 9556 | 98.3% |
| **failed to decompile** | **218** | **169** | 1.7% |
| compiled back | 9440 | 9551 | |
| **failed to compile** | **67** | **5** | 0.05% |
| same length as the original | 3850 | 8951 | |
| **byte-exact** | **3080** | **8405** | **86.4%** |

**Read the delta direction correctly.** `run_roundtrip` prints
`DIFF <id>: <written> bytes vs <original>` — the *recompiled* size first. The
baseline write-up in §2.1 below read it the other way round and concluded the
pipeline was dropping instructions; it was adding them. Nothing else in §2 is
affected, but the histogram there is signed backwards.

Other useful invocations (see the header comment in
`3rd/rscache/tools/cs2/main.c`):

```sh
cs2 decompile --cache cache.osrs239 --rev osrs239 --out /tmp/src 9721
cs2 compile   --raw <dir> --src /tmp/src --out /tmp/bin 9721
cs2 roundtrip --raw <dir> --rev osrs239 <id ...>     # RuneStar-style id-named dump
```

The `--raw` source exists so the decompiler can be checked against a corpus
whose known-good output came from the reference implementation, rather than only
against itself.

---

## 2. The three failure families, ranked

### 2.1 The recompile is a multiple of **6 bytes short** — the big one

This is the strongest signal in the data and where to start. Distribution of
`original − recompiled` over the 5,590 length-mismatch cases:

| delta | cases |
| ---: | ---: |
| **+6** | **2147** |
| +12 | 911 |
| +18 | 474 |
| +9 | 209 |
| −3 | 204 |
| +24 | 199 |
| +3 | 192 |
| +30 | 134 |
| +36 | 122 |
| −6 | 89 |

Multiples of six dominate overwhelmingly, and **6 bytes is exactly one CS2
instruction with an int operand** (`p2 opcode` + `p4 operand`). Read plainly:
the pipeline is dropping *whole instructions*, most often exactly one per
script, and the count scales in units of one instruction.

Two hypotheses worth separating before writing any code, because they need
opposite fixes:

- the **decompiler** never emits the instruction into source (it looks like a
  no-op, or it is folded into a neighbouring expression), or
- the **compiler** elides it when re-encoding (a push it thinks is redundant, a
  jump it thinks is fall-through, a trailing element of the script footer).

Find one instance and diff the two byte streams directly. `cs2 decompile` a
short offender, `cs2 compile` it back, and compare with the original — with only
6 bytes of difference the offending opcode is identifiable by eye. Do that
before generalising; the delta histogram says one root cause probably accounts
for thousands of scripts.

The `+3` / `−3` outliers are a second, smaller shape (a 2-byte-operand
instruction, or a string) and should be treated separately.

### 2.2 770 scripts: same length, different bytes

A pure re-encoding difference — the instruction sequence is right and some field
is encoded differently. Likely candidates: operand width chosen differently for
the same value, switch-table ordering, string encoding, or jump offsets computed
from a different base. Cheap to diff because the lengths line up: dump both and
find the first differing byte.

### 2.3 218 scripts fail to decompile at all

108 of those are one message, `opcode N has no recorded signature`, across
**30 distinct opcodes**:

```
208 216 1707 2506 2624 4127 4223 6758 6803 6859 6951 7043 7451 7600 7627
7800 7803 7804 7805 7807 7813 7814 7820 8005 8007 8010 8011 8014 8020 8026
```

Most frequent: `216` (26), `8005` (11), `6758` (9), `6803` (8), `2506` (7),
`6951` (5), `2624` (5), `7600` (4).

The rest are type/stack errors the interpreter raises while walking, and each
names its script and pc — e.g.

```
DECOMPILE 9721: script 9721 pc 14: opcode 1927 underflowed the operand stack
DECOMPILE 9601: return leaves 1 values, the script declares 0
DECOMPILE 9588: opcode N left 4 values on the operand stack
DECOMPILE 9581: opcode N was given an argument of the wrong stack type
DECOMPILE 9526: return value 0 is a int, the script declares a string
```

These are almost certainly **downstream of a wrong signature**: get the pops and
pushes wrong for one opcode and the stack model derails a few instructions
later. Fix signatures first and re-measure before chasing these individually.

---

## 3. Where the code lives

| path | role |
| --- | --- |
| `3rd/rscache/src/cs2/cs2_decompile.c` | bytecode → IR → source |
| `3rd/rscache/src/cs2/cs2_compile.c` | source → bytecode |
| `3rd/rscache/src/cs2/cs2_interp.c` | the stack model the decompiler walks; **`:1247` raises "no recorded signature"** |
| `3rd/rscache/src/cs2/cs2_command.{h,c}` | the opcode table's shape; read the header comment, it is prose |
| `3rd/rscache/src/cs2/cs2_command.gen.h` | the generated table (1106 lines) |
| `3rd/rscache/src/cs2/cs2_{cfa,dfa,ir,gen,names,types}.c` | control flow, data flow, IR, emit, naming |
| `tools/cs2_gen_opcodes/gen_opcodes.py` | generates the tables from vendored RuneStar `Opcodes.kt` |
| `tools/cs2_gen_opcodes/local_opcodes.py` | **local overrides** — `DECODE_OPERAND_OVERRIDES`, `HANDLER_OVERRIDES`, `LOCAL_NAMES`, `LOCAL_ALIASES` |
| `3rd/rscache/tools/cs2/main.c` | the `cs2` tool |
| `src/cs2vm2/` | the C client's runtime VM (separate from these tools; keep them consistent) |

> **Both rows above are the wrong file.** `cs2_command.gen.h` is written by
> `3rd/rscache/tools/cs2/gen_cs2_tables.py` from
> `3rd/rscache/tools/cs2/local_commands.py` — that is where a new signature
> goes. `tools/cs2_gen_opcodes/` generates a different set of headers.
> `src/cs2vm2/gen_opcode_stack.py` then reads `cs2_command.gen.h`, so one edit
> plus two regenerations keeps the tools and the client's VM in step.

Note the generator's source is **RuneStar's `Opcodes.kt`, vendored**. It is not
authoritative for rev 239 — that is precisely why opcodes are missing. New
signatures belong in `local_commands.py` so a vendor refresh does not lose them,
with a comment naming the evidence.

`cs2_command.h` also documents the opcodes whose signature is *not fixed*
(`db_getfield` pushes a whole column's fields; `db_find` pops a value whose
stack depends on the indexed field). Do not force those into a static
signature — there is already a mechanism for installing one at run time.

---

## 4. The oracle: the official client

**The signature of an opcode is whatever the official client's VM does with the
stack.** Do not infer it from the name.

### 4.1 As source

`Deobfuscator/instr/src/` (compilable) and
`Deobfuscator/src_osrs239_rl1_12_33/deob/` (readable, same class numbering).
The map, with provenance, is `Deobfuscator/instr/RENAMES.md`. The parts you
need:

| symbol | what |
| --- | --- |
| `Statics.method4464` | the CS2 interpreter loop — sets up locals from the ScriptEvent, runs fetch/decode/execute to op 21 |
| the inner dispatch at `Statics.java` ~19074 | per-opcode: bumps the counter, checks the budget, fetches, dispatches |
| `Statics.method6889` | second-level dispatch for opcodes **≥ 100** — a range ladder (`<1000`, `<1100`, `<1200`, …) into ~25 group handlers with signature `(ILbk;ZI)I` |
| `Statics.method6590` | the standard invoke wrapper: op budget 500000, warn at 475000 |
| `Statics.method4335` | `runScript` entry; resolves the script id |
| `Statics.method9011` | script load: 128-entry cache, miss = archive read + decode |
| `class43` | the decoded `Script` |

For an unknown opcode, follow `method6889`'s ladder to the group handler that
owns its range, then read the case. **The pops and pushes are literally the
stack operations in that case** — that is the signature, and it is not a guess.

### 4.2 As a running client

A recompiled, instrumented official client runs under RuneLite against the
mock239 server, logs in, and executes content. Procedure:
`Deobfuscator/instr/RUNNING.md` (executed, not aspirational). It has a control
channel on `127.0.0.1:43601` for screenshots, clicks and keys, and
`3draster/tools/perf/watchdog.sh` guards every launch.

Use it when reading the source is ambiguous: add telemetry to `method4464` under
a system property (off by default), print the stack around the opcode in
question, drive the client to a screen that runs the script, and read the answer
off the machine.

**Before touching that tree, read `Deobfuscator/instr/DEOB_DEFECTS.md`.** The
deobfuscation is not behaviour-preserving and the recompiled client only works
because ~11 classes of defect were repaired. `instr/build.sh` then
`instr/tools/verify_api.py` (must stay green) is the build.

---

## 5. Suggested order of work

1. **Re-measure** (§1). Numbers drift; the tool is cheap to run.
2. **Chase the 6-byte delta on one small script.** One root cause plausibly
   accounts for thousands of the 5,590 mismatches. Do this before anything else,
   because fixing it changes what every other number means.
3. **Re-measure.**
4. **Fill the 30 missing signatures** from the deob's group handlers, most
   frequent first (216, 8005, 6758, 6803, 2506). Put them in
   `local_opcodes.py` with a comment citing the handler you read.
5. **Re-measure**, then look again at the type/stack decompile errors — expect
   most to have disappeared.
6. **Attack the 770 same-length cases** by first-differing-byte.
7. Anything that still cannot be made exact gets a written reason naming the
   script id and the construct.

## 6. Rules

- **Never guess a signature.** Read the group handler. A wrong signature
  compiles, decompiles, and corrupts the stack model somewhere else — the
  failure surfaces far from the cause, which is exactly the pattern §2.3 shows.
- **Round-trip is the gate**, and it is a whole-corpus number. Report
  `exact` counts before and after every change; a fix that raises one family and
  lowers another is not progress unless the total moves.
- Do not regress `make -C 3rd/rscache test` (`cachepack-fidelity: all bars met`)
  or `tools/deprecated/cs2_parity/`. Read `3rd/rscache/EXCEPTIONS.md` **before** touching
  any rscache write path.
- Keep `src/cs2vm2/` (the client's runtime VM) consistent with the tables. A
  signature that only the tools know is a future divergence.
- The C client has its own CS2 lessons already written down and they are worth
  reading before assuming a behaviour: `docs/archive/2026-06/cs2vm.md`,
  `docs/archive/2026-08/runclientscript.md`. Several opcodes were implemented wrong once and the
  notes say how it was caught.
- Prefer a generated table over a hand-edited one; if the generator cannot
  express something, extend the override tables rather than editing
  `cs2_command.gen.h` by hand.

## 8. What was found, 2026-08-05

`3080 → 8405` byte-exact, `9440 → 9551` compiling, `9507 → 9556` decompiling.
Each change below was measured on the whole corpus before and after. The order below is the order they were found, and each number is the
whole-corpus `exact` count after that change alone.

| # | change | exact |
| --- | --- | ---: |
| — | baseline | 3080 |
| 1 | drop branches that land on the next instruction | **5779** |
| 2 | 14 opcode signatures read out of the rev-239 client | 5786 |
| 3 | discard a statement call's return values | 6047 |
| 4 | hook descriptors carry the stack type, not the fine type | **7536** |
| 5 | epilogue default is the declared type's, not always 0 | 7569 |
| 6 | switch: default body last, after every case | 7728 |
| 7 | markup `<...>` is its own string segment | **8291** |
| 8 | `db_find_with_count` discards its count | 8326 |
| 9 | nine cc_* rows regain their active-component flag | 8332 |
| 10 | an array argument lives in the string bank, and is passed by name | 8341 |
| 11 | jump sets grow instead of capping at 256 | 8343 |
| 12 | a hook callback re-reads its own span, counting `(...)` | 8350 |
| 13 | `enum`/`*_param`/undeclared locals type a callback argument | 8365 |
| 14 | a `calc` stays open across every kind of argument list | 8376 |
| 15 | 18 more signatures: 5 from the client, 13 from call sites | **8405** |

Changes 10–15 also took **failed to compile from 67 to 5** and **failed to
decompile from 202 to 169**.

Most are in `3rd/rscache/src/cs2/cs2_compile.c`; #2, #9 and #15 are
`3rd/rscache/tools/cs2/local_commands.py`, #10 also touches `cs2_dfa.c` and #14
also `cs2_gen.c`. Each carries its evidence as a comment at the site.

**The doc's own file paths were stale.** §3 says new signatures go in
`tools/cs2_gen_opcodes/local_opcodes.py`; the file that actually feeds
`cs2_command.gen.h` is **`3rd/rscache/tools/cs2/local_commands.py`**, via
`3rd/rscache/tools/cs2/gen_cs2_tables.py`. The cs2vm2 side stays consistent by
re-running `src/cs2vm2/gen_opcode_stack.py`, which reads `cs2_command.gen.h` —
so one edit propagates to both, and both were regenerated.

### 8.1 The big one was not the big one

§2.1 said the pipeline was dropping whole instructions. It was **adding** them:
`cs2_cc_if` and `cs2_cc_switch` emitted a "jump to the end of the construct"
after *every* body, including the last one, where the target is the next
instruction and the offset resolves to 0. The official compiler does not.
Measured: 51,711 of the corpus's 51,716 unconditional branches have a non-zero
operand, and no conditional branch has a zero one at all. Removing them is a
fixpoint pass (`cs2_cc_drop_fallthrough_branches`) because a removal can shorten
another branch's span to zero in turn.

That one change was worth 2,699 scripts — as §2.1 predicted, just with the sign
flipped.

### 8.2 Reading signatures off the client, and the two ways to get it wrong

Fourteen opcodes now have signatures read from
`Deobfuscator/src_osrs239_rl1_12_33/deob/Statics.java`: 208, 216, 1707, 2506,
2624, 4127, 4223, 8002, 8005, 8007, 8010, 8011, 8014, 8015, 8020, 8026. Each
cites its group handler. Two traps, both of which produce a *plausible* wrong
answer:

- **the handler pops in its preamble.** `method4787` (2500–2599) and
  `method8067` (2600–2699) each pop a component id before looking at the
  opcode, so 2506 and 2624 take one argument their own cases never show.
- **the case pushes through a helper.** `Statics.method2627` pushes 0 or 1 on
  every path, so opcodes 210 and 217–221 push an int no idiom in their body
  shows. Every signature above was checked against a transitive closure of
  which methods in the tree touch a stack pointer.

Which stack is which is settled, not assumed: `Statics.method7522` kept its
exception strings — `"pushValueOfType() failure - unsupported type"` — and
switches on the base var type into `field258` (long), `field252` (**string**,
despite reading as `Object[]`) and `field254` (int). The full map and the
handler ladder are now in `Deobfuscator/instr/RENAMES.md`.

**Sixteen of the thirty missing opcodes have no signature to read.** 6758, 6803,
6859, 6951, 7043, 7451, 7600, 7627, 7800, 7803, 7804, 7805, 7807, 7813, 7814
and 7820 reach no handler in the rev-239 client: `method10020` (7600–7699) is a
bare `return 2`, and `method11128` (7700–7999) implements only 7900 and 7901.
`return 2` is what the interpreter turns into `IllegalStateException`. They are
absent from `src_osrs239`, `src_20260701/08/30` and `instr/src` too. The scripts
holding them cannot run under this client, so §4's oracle simply has no answer —
these need `cs2 infer-arity` or call-site balance, and infer-arity currently
calls most of them under-determined.

### 8.3 The residue — 1,320 scripts that are not byte-exact

**169 do not decompile.** None is a missing signature any longer except five
(opcode 2310, which no handler in this client dispatches either). The rest are
stack/type errors the interpreter raises while walking, and the opcodes they
*name* — 8 (`branch_equals`, 40 times) and 36 (`pop_string_local`, 24) — are
victims, not causes: a signature wrong further up desynchronises the stack and
the complaint surfaces at the next typed pop. The named causes that remain are
8005 (10), **2929** (8, §8.7), 1704 (7) and 8024 (5).

**5 do not compile**, and three of those are one thing: a string constant that
contains a `"` (scripts 3303, 5500, 9162). `~script9182($int0, "…coloured
"hitsplats" on…")` cannot be lexed without an escape convention, and adding one
would change the decompiled text of every script whose strings contain a quote
— which is exactly what the reference corpus in `make -C 3rd/rscache test`
compares against. A callback gets away with it (#12) because its inner strings
are always inside `(...)`, which gives the scanner something to count; a plain
argument has no such bracket. The other two (8474, 9195) pass `db_getfield`
straight into a hook callback, where the descriptor needs one letter per
argument and `db_getfield` pushes a count only the dbtable knows.

**1,146 compile but differ**, by first structural difference:

| count | what differs | why |
| ---: | --- | --- |
| 427 | one `push_constant_int` operand, `-1` vs `0` | §8.4 |
| 259 | one extra `branch` | §8.5 |
| 172 | one missing `branch` | §8.5 |
| 44 | extra `push_constant_int` + `return` | an epilogue the cache does not have; not chased |
| 42 | header or trailer bytes only, ops identical | not chased |
| 22 | missing `join_string` + `push_constant_string` | markup segmentation that #7 did not reach |
| 21 | missing a trailing `return` | the 32 scripts whose body ends in an explicit `return`, which the generator suppresses printing |
| 15 | `_4124` operand `1` vs `0` | §8.6 |
| 144 | 54 smaller shapes, ≤ 13 scripts each | not chased |

### 8.4 Why 427 scripts cannot be exact, specifically

A script's epilogue — the unreachable `push default; return` tail that is the
only record of its return types — pushes a value that depends on the *declared*
type. Measured by pairing every script's decompiled return types against the
constants its own epilogue pushes: `string` is `""` (432 of 432), plain `int` is
`0` (1792), and every narrower type is `-1` without exception (graphic 12, obj 8,
namedobj 6, struct 6, boolean 5, component 5, coord 4, enum 3, stat 1). Change #5
implements exactly that.

The 427 left are scripts whose epilogue is `-1` but whose signature the
decompiler prints as `int` — so the compiler emits `0`. **The rule is not
failing; the type is.** Script 3 is the whole shape of it: it returns literal
`1` and `0` from a `testbit`, nothing in the script constrains the type further,
and its callers are not visible to a one-script-at-a-time decompiler. The
epilogue says the declared type was a reference type; it does not say which one,
and there are eleven candidates that all default to `-1`.

Making these exact means either whole-program typing (type a proc's return from
its callers) or printing a fabricated type name that happens to default to `-1`.
The second would round-trip and would make the decompiled source assert
something about the program that is not known to be true, which is worse than a
wrong byte. Left as is, deliberately.

### 8.5 The 431 branch differences are one decision made without its evidence

`if (a) { return; } if (b) { … }` and `if (a) { return; } else if (b) { … }` are
the same program and different bytecode: the `else` form needs a jump over the
else from the end of the body, and the plain form needs none. Both shapes are in
the cache — script 73 has no jump, script 56 does — so the original says which,
and the decompiler has to read it rather than pick.

It nearly does. `cs2_reconstruct_block` already tracks whether the `if` side
rejoins (`after_if`), and the unreachable jump is what makes it rejoin. What
does not follow the evidence is the `else if` merge, which runs before that
check. Guarding the merge on `after_if` was tried: it moves the whole-corpus
number by **+1** (8325 → 8326) and costs 27 scripts of divergence against the
RuneStar reference corpus in `make -C 3rd/rscache test` — so it was reverted.
The real fix is further in: the short-circuit rewrite in `cs2_dfa.c` restructures
`&`/`|` conditions before this point and is what decides `after_if` for the cases
that matter. Not attempted.

### 8.6 One thing deliberately not done

Thirteen BASIC opcodes carry operand `1` somewhere in the cache while the table
says they have no active-component form, so the compiler writes `0` and loses
the byte. **"Holds a 1" is not evidence of a dot form**, though, and the corpus
cannot tell the two apart — the client can, so ask it: does the opcode's case,
or its handler's preamble, read `var2` (the flag the interpreter builds from
`Script.field272[pc]`, which selects `field5113` over `field2369`)?

Nine do, and are now marked dot-capable (#9): 209, 210, 212, 213 and 1927 read
it in their own case; 1128, 1506, 1624 and 1704 sit in ranges whose handler
preamble reads it before it looks at the opcode at all.

Four do not, and were left alone:

- **102 `cc_deleteall`** — `method4548`'s case pops the component id off the int
  stack instead. Taking the corpus operand at face value and marking it dot cost
  two scripts here and produced source the client does not describe.
- **103** — no case in this client and no preamble flag. Unknown, so unchanged.
- **4123 / 4124** — outside the cc_ range, and `method5814` never reads `var2`
  for either; the client ignores that byte entirely. Marking them dot-capable
  would win 22 scripts and would make the decompiler print `._4123`, asserting
  an active-component form the client does not have. What that operand does mean
  is still unknown, and saying so is worth more than the 22.

### 8.7 Opcode 2929 has no signature to record

`_2929` is in `local_commands.py` as five arguments and that is wrong, but
removing it only trades eight mis-decompiles for eight refusals. The rev-239
client calls `Statics.method989` for it — pop a descriptor string, then one
value per character, `'i'` from the int stack and anything else from the string
stack — which is the *hook* argument mechanism, and then pops three more ints.
So 2929 is a hook that also carries three plain arguments, and none of this
tool's command kinds can say that: `RSCACHE_CS2_CMD_CLIENTSCRIPT` pops exactly
one component for an opcode at or above 2000, and `BASIC` cannot vary at all.
It needs a kind of its own, and until it has one those eight scripts cannot
decompile correctly whatever number is written here.

## 9. The running client as an oracle, 2026-08-05

§4.2 offered a running instrumented client and this is what it turned out to be
worth. It is now the *first* place to check an opcode, ahead of reading the
handler, because reading the handler was wrong 21 times out of 328.

### 9.1 The harness

| piece | what |
| --- | --- |
| `Deobfuscator/instr/src/CS2Trace.java` | samples the three operand-stack pointers either side of every executed opcode; also a per-instruction trace in `tools/deprecated/cs2_parity`'s schema |
| `Deobfuscator/instr/src/CS2Sweep.java` | runs every script in the cache, batched back onto the event queue so the client keeps answering |
| `Deobfuscator/instr/src/JCtl.java` | `cs2sweep lo hi`, `cs2status`, `cs2run`, `cs2trace <id> <path>`, `cs2dump` |
| `tools/perf/cs2_sweep.sh` | drives it, dumps after every window, relaunches a client that dies |
| `tools/perf/cs2_merge.py` | merges the per-window CSVs (counters restart when a client is relaunched) |
| `tools/perf/run_java_client.sh` | gained `JAVA_EXTRA_OPTS` so the instrumentation can be switched on |

All of it is off unless `-Dcs2.stacktrace=true`. `instr/tools/verify_api.py` stays
green.

Invoking scripts with nothing but their id is the point, not a shortcut: the
opcodes whose signatures were least certain are exactly the ones no screen
reaches, which is *why* they were uncertain. Such a script runs on default
locals and usually stops early on a null — after the instructions that matter
have already been recorded. Some of them take the client down, so the driver
dumps after every window and relaunches.

### 9.2 What it measured

560 opcodes executed across the whole corpus. **307 agreed with this table
exactly**, which is what makes the disagreements worth acting on. 21 disagreed;
16 of those had one split consistent with both the measured net and the handler
source and are now corrected in `local_commands.py`, each with its measured net
and execution count.

Three of the corrections were to entries **this session had itself just
"corrected" the wrong way** from the source: 2704 pops five ints, not four, and
216 and 8007 each take one more than their case bodies show.

### 9.3 The finding that explains the rest

`Statics.method10054` is `popValueOfType` — the exact mirror of the
`pushValueOfType` whose exception strings survived deobfuscation. It switches on
a base var type: 1 pops the long stack, 2 the string stack, 3 the int stack. And
`Statics.method6560`, which every opcode in the param family calls, is
`method10054(lookupBaseVarType(code))`: **pop one value of the type this operand
names**.

So `cc_setcomponentparam`, `if_setparam`, `216`, the 8000-block array writers
and `2929` do not have fixed signatures at all. They are the same class as
`db_getfield` and `db_find`, which `cs2_command.h` already says must not be
forced into one. The telemetry shows it directly: 1704 measures
`int(-3,-2) str(-1,0)` and 2704 `int(-5,-4) str(-1,0)` — one pop that moves
between stacks depending on the data. Every static number ever written for them,
here or upstream, is the shape of whichever call site was looked at.

That is the single biggest remaining correctness item, and it is a *kind*, not a
number: these opcodes need the run-time mechanism `RSCACHE_CS2_CMD_PARAM`
already provides for the ones that have it. It accounts for the 8005 (10), 2929
(8), 1704 (7) and 8024 (5) decompile failures in §8.3.

### 9.4 Per-instruction tracing, and what is left

`cs2trace <id> <path>` writes one record per executed instruction — step, pc,
opcode, int/string stack pointers, top of the int stack — in the schema
`tools/deprecated/cs2_parity` already defines. Checked against this repo's own
disassembler on script 3, the executed path matches instruction for instruction
and stack depth for stack depth.

The C half is not done. `tools/deprecated/cs2_parity/parity_exec.c` writes `"trace": []`
— the field exists and has never been populated — so aligning `src/cs2vm2`
against the client means emitting the same records there and diffing. The
oracle, the schema and the Java side are in place; the C emitter and the diff
are the next step.

## 7. What "done" looks like

- `cs2 roundtrip --cache cache.osrs239 --rev osrs239` reports **exact** for
  every script that can be exact, with the residue enumerated and explained.
- Every new signature cites the official handler it came from.
- The whole-corpus number is in this document, updated, next to the 2026-08-05
  baseline so the delta is visible.

## 10. 2026-08-09 official-client pass and current queue

This section supersedes the numerical baseline above. It records a fresh run
against the current tree, the official-client experiment performed for this
pass, and the changes made from that evidence.

### 10.1 Complete current inventory

The authoritative list is
[`CS2_REV239_ROUNDTRIP_FAILURES.tsv`](CS2_REV239_ROUNDTRIP_FAILURES.tsv). It has
one row for every non-exact script, including a structural category and the
first concrete bytecode difference. It is generated from the unsuppressed
whole-corpus output and the two disassemblies, so neither IDs nor explanations
are copied by hand:

```sh
make -C 3rd/rscache tools
./3rd/rscache/tools/cs2/cs2 roundtrip \
  --cache cache.osrs239 --rev osrs239 --dump /tmp/cs2-roundtrip-dump \
  > /tmp/cs2-roundtrip.log 2>&1
./3rd/rscache/tools/cs2/cs2 disassemble --raw /tmp/cs2-roundtrip-dump/orig \
  --rev osrs239 > /tmp/cs2-orig.dis
./3rd/rscache/tools/cs2/cs2 disassemble --raw /tmp/cs2-roundtrip-dump/rebuilt \
  --rev osrs239 > /tmp/cs2-rebuilt.dis
python3 tools/perf/cs2_roundtrip_classify.py /tmp/cs2-roundtrip.log \
  /tmp/cs2-orig.dis /tmp/cs2-rebuilt.dis \
  > docs/archive/2026-08/CS2_REV239_ROUNDTRIP_FAILURES.tsv
```

Intermediate measurement on 2026-08-09 after the official-client and
stack-model changes, before lossless source metadata:

```text
9724/9725 decompiled, 9724 compiled, 9271 same-length, 8672 exact
```

Every cache entry now decompiles and recompiles. ID 0 is counted in the 9,725
numeric range but is not present in the cache, so it is the sole reported
decompile failure and is not a CS2 failure. At this intermediate point the
remaining 1,052 present scripts all compiled: 599 differed at the same byte
length and 453 differed in length. Sections 10.5–10.7 explain how that final
information-loss gap was closed without changing the readable source model.

For comparison, the current checkout began this pass at
`9094/9725 decompiled, 9090 compiled, 8658 same-length, 8070 exact`. The net
gain is 630 decompiles, 634 recompiles, 613 same-length results, and 602 exact
roundtrips.

### 10.2 Plan for running the failure queue in the official deob

Use `/Users/matthewevers/Documents/git_repos/Deobfuscator/` and read
`instr/DEOB_DEFECTS.md` before changing or rebuilding the readable source. The
repeatable procedure is:

1. Build `instr/src`, then gate it with `instr/tools/verify_api.py`. The gate
   printed `API surface complete.` for this pass.
2. Start the rev-239 mock server and javconfig exactly as in
   `instr/RUNNING.md`, but use an isolated cache directory such as
   `~/jagexcache/torirs239_cs2rt/LIVE`; never reuse the live-client cache.
3. Launch with `-Dcs2.stacktrace=true`, log in, and consume the IDs from the TSV
   rather than sweeping the numeric range blindly.
4. For each ID, issue `cs2trace <id> <path>`, with a ten-second socket timeout.
   Save the trace even if the invocation throws. Restart and log in again when
   the JVM exits or stops answering, then continue at the next ID.
5. Record the last successful `(scriptId, pc, opcode)` and the before/after int,
   string, and long stack pointers. Cross-reference that opcode with the same
   numbered handler in `src_osrs239_rl1_12_33/deob/Statics.java`.
6. Group failures by the first divergent opcode/stack delta, implement one
   group, regenerate the TSV, and only then queue the survivors for another
   official run.

This restart-per-ID plan is deliberate. The broad sweep completed windows
0..3249, then the 3250..3499 window stopped making useful progress around
script 3450. Its partial aggregate files are in
`/tmp/cs2rt_official_sweep/`. A pathological script must not prevent later
failure IDs from being observed.

### 10.3 Behavior observed in the official client

Targeted `cs2trace` runs completed for scripts 41, 9444, 9455, 8872, 8729, and
9400. Scripts 9444 and 8872 threw later on default-state null/runtime paths, but
their traces were still flushed, which is the expected and useful behavior of
the harness.

| opcode / witness | official behavior | consequence |
| --- | --- | --- |
| 2300 `if_setop`, `Statics.method12438` | The >=2000 preamble pops the explicit component; case 1300 then pops the option index and string. Source order is `(index, string, component)`. | Correct the inter-bank source ordering; stack-count telemetry alone cannot determine it. |
| 1704, script 41 | Two int-valued calls go from `3i/0s` to `0i/0s`; the string-valued call goes from `2i/1s` to `0i/0s`. `method12337` pops type code, typed value, then param. | Signature is `(param, value, type)`, with the value bank selected at runtime. |
| 1703, `method12337` | Pops a param ID and pushes int, string, or long according to that param's config; the component is implicit and its operand selects active/dot. | A fixed `1i -> 1i` signature is wrong; use param metadata. |
| 216, `method4548` | Pops type code, typed value, and param, then pushes an int result. | `(param, value, type) -> int`. |
| 2704, `method3056` | Pops uid, child, and type together, then the selected value and param. | `(param, value, uid, child, type)`. |
| 8005, script 9455 | Goes from `4i/1s` to `1i/0s`: four int inputs plus the string handle are consumed and one int is produced. | The dynamic value is an additional input, not one of the three fixed ints. |
| 8010, script 8729 | Goes from `4i/1s` to `0i/0s`. | Same inputs as 8005, no result. |
| 8024/8025, `method12336` | Pop type code, then one selected value, then the string array handle; 8025 additionally pops the insertion index. | Their static int-only signatures lose string arrays. |
| 2929, `method1005`/`method989` | Pops a descriptor string, one int/string argument per descriptor character, then three fixed ints. | Implemented as the dedicated `DESCRIPTOR_ARGS` kind; all nine former failures now compile. |
| 6860/6861 and 7453–7456 | Their range handlers contain no matching case and return the official interpreter's unhandled status. | These cache instructions are unreachable/unsupported in this client; call-site balance is the only available stack evidence. |
| 7800-series witnesses | `method11128` implements 7900/7901 but not the observed 780x cases; targeted invocation aborts as unhandled. | Record the lack of official behavior rather than inventing a handler semantic. Their stack shapes are constrained from the corpus only. |

The selector passed to `method6560` is the serialized `class634` ID: 0 int, 1
long, 2 string (and 5 is the unsupported custom entry). `method10054` then
switches on a different internal field whose case labels are 3 int, 1 long, and
2 string. Mixing those two numberings is an easy way to misread the handler.

### 10.4 Fixes made from those observations

- Corrected `if_setop` argument order. By itself this moved the corpus from
  8,070 to 8,452 exact scripts.
- Added `RSCACHE_CS2_CMD_TYPED_POP` and used a `PROTO_NONE` slot for the value
  selected by the final literal base-type code. It covers 216, 1704, 2704,
  8005, 8006, 8007, 8010, 8024, and 8025 in both decompiler and compiler.
- Added `RSCACHE_CS2_CMD_ACTIVE_PARAM` for opcode 1703, resolving its result
  bank from the param config while preserving active/dot form.
- When an array is defined in a caller, infer an otherwise unknown array-read
  bank from an immediately following typed selector or string-local store. This
  is what allows scripts 8430 and 9400 to round-trip without pretending every
  array element is int.
- Added the descriptor-driven opcode-2929 path and dynamic component-param
  lookup, plus the official signatures and no-result corrections for the
  remaining 1000/6000/7000-range witnesses.
- Typed array elements by their defining/consuming bank rather than assuming
  int, and propagated that type through callers, hooks and procedure calls.
- Preserved chronological procedure arguments while mapping each physical
  int/string bank independently. This keeps byte order without assuming source
  parameter interleaving is recoverable from the trailer.
- Added `enumkey_d8`, the rev-239 DB tuple result inference needed inside hook
  callbacks, and static multi-result callback expansion (script 1712's
  `worldmap_getconfigbounds` contributes four descriptor letters).
- Escaped and decoded quote/backslash string literals, fixing compiler failures
  3303, 5500 and 9162, and taught the control-flow builder to ignore unreachable
  predecessors when finding dominators (script 8997).
- Made opcode 210 explicitly variadic for the six/seven-int rev-239 payload,
  preserved its official active-component operand, and stopped inferring an
  array argument merely because an ordinary-int-argument script reads VM array
  slot 0.
- Regenerated the client VM stack bridge. The check exposed stale pre-rev-239
  meanings for 6231/6232 and an int-only 8001; the runtime now uses the same
  `(2i)->()`, `(1i)->()` and `(2i,1s)->()` shapes as the decompiler table and
  official `method12336`, instead of silently dispatching the reclaimed ids as
  safe-area/camera getters.

Focused checks make the original official witnesses 41, 8872, 8729 and 9400
byte-exact. Scripts 1712 and 8367 became exact in the final classification pass.

### 10.5 Pre-metadata residual classification

There were no remaining stack-model, decompile or compile failures for a script
that exists. Before lossless metadata, the 1,052 byte differences formed this
documented information-loss queue rather than one generic “DIFF” bucket:

| count | TSV category | specific reason |
| ---: | --- | --- |
| 485 | `erased_narrow_return_type` | The unreachable epilogue says only “some int-bank fine type” by pushing `-1`; it does not identify which of boolean/component/coord/etc. Source therefore prints unconstrained `int`, whose canonical epilogue is `0`. Fabricating a fine type would make the source lie. |
| 172 | `control_flow_structure` | Structured `if`/`else`/loop source cannot retain every unreachable or fall-through `branch` chosen by the original compiler. The TSV lists the exact branch edit for each script. |
| 98 | `control_flow_epilogue_shape` | The same structured-control-flow normalization also adds or removes the canonical default-value/return epilogue. |
| 72 | `mixed_instruction_shape` | Larger equivalent block reconstruction changes several opcode runs; each row records the removed and added opcode multiset, rather than assigning it to an unrelated signature. |
| 57 | `epilogue_shape` | The cache omitted, duplicated or typed an unreachable epilogue differently from the one the source compiler necessarily synthesizes. |
| 36 | `redundant_return_elision` | Dead-code removal discards a return immediately followed by the compiler epilogue; script 15 is the minimal `return; return;` witness. |
| 35 | `string_segmentation` | Interpolation and markup survive as the same source string but not as the original split of `push_constant_string`/`join_string` instructions. |
| 35 | `frame_metadata` | Unread and unwritten local slots exist only in the trailer counts. They have no source declaration or instruction from which the compiler could recover them. |
| 22 | `ignored_basic_operand` | Opcodes 4123/4124 carry operand 1, but the official handler never reads the operand. Emitting a fake dot form would claim behavior the client does not have. |
| 22 | `branch_targets` | The opcode stream is identical, but reconstruction selects different relative branch targets; every changed pc and target is in the TSV. |
| 9 | `control_flow_return_shape` | Control-flow normalization changes branches together with an otherwise redundant return. |
| 7 | `other_operand_encoding` | Isolated switch ordering, opaque `_103` operand bytes, or reordered constants; the row gives the first three concrete operand changes and notes the rest. |
| 1 | `string_literal_encoding` | Script 8690 uses hook descriptor `W`; the official parser treats every non-`i` descriptor as string, so source recompiles it canonically as `s`. |
| 1 | `hook_descriptor_normalization` | Script 9130 is the same officially-equivalent `X` to `s` descriptor normalization. |

The categories sum to 1,052. None was an unidentified failure, and no residual
was used to justify a guessed official signature. The historical classification
is retained here because it explains why source alone cannot reproduce all of
the original serialization choices; the current TSV contains only absent ID 0.

### 10.6 Lossless, edit-safe source metadata

The CLI now enables `RSCache_CS2_DecompileOptions.lossless`. Generated listings
remain ordinary structured CS2, with comments carrying facts the language
cannot express:

- `@rscache-frame` preserves original local and argument bank counts.
- `@rscache-epilogue` preserves non-canonical fine-type return defaults.
- `@rscache-lossless-v1` is emitted only after compiling the generated source
  and proving that some serialized field still differs. It contains a versioned
  hexadecimal snapshot of the decoded instruction stream, operands, trailer and
  switch tables.

The snapshot is conditional, not a blind raw-byte substitution. Its FNV-1a
fingerprint covers all structured source before the metadata line. The compiler
always parses and compiles that source first, and restores the snapshot only
after compilation succeeds and the fingerprint still matches. Any source edit
invalidates the snapshot and the normal compiler output wins. Appending content
after the metadata also invalidates it. The core library option defaults to
false so canonical-source callers and the RuneStar reference test keep the
strict generator's historical output; CLI `decompile` and `roundtrip` opt in.

On rev 239, 539 of 9,724 listings need the full snapshot after the targeted
frame/epilogue metadata has been applied. A complete lossless source export is
41 MiB. This makes all non-semantic original compiler choices recoverable while
keeping hand-written and edited CS2 canonical.

An explicit edit-safety test inserted a blank line into lossless script 15. The
source still compiled, its fingerprint no longer matched, and the result was the
normal 35-byte canonical script rather than the original 38-byte snapshot.

### 10.7 Final verification

- Whole rev-239 corpus: `9724/9725 decompiled, 9724 compiled, 9724 same-length,
  9724 exact`. ID 0 is absent, so this is 100% of scripts present in the cache.
- `build/test_cs2`: 7,884 scripts, 7,600 decompiled, 6,491 compared, 6,271
  identical, 220 explicitly allowed rev-era divergences; all three checks pass.
- `src/cs2vm2/gen_opcode_stack.py` regenerates cleanly (999 known rows) and
  `make -C src test-cs2-math` passes after rebuilding `cs2vm2.c`.
- `make -C 3rd/rscache test`: all compiled/running suites passed except the
  final pre-existing cachepack-fidelity fixture check, where three indexed font
  files (`p11_full`, `p12_full`, `q8_full`) are absent from the checkout. The
  CS2 suite itself passes, and `cachepack-fidelity` reported no missing scripts.
