I read every task body in the client and traced each to where it is started. Nothing in the repo changed. There are 155 client task bodies outside tests, plus one server connection coroutine I left out.

Counts come from a script over the wait macros, so a few tasks may be filed under the wrong wait kind.

1. Waiting: the distinct things a task waits on
Wait	Tasks	Who
Its own read or write	about 90	Every cache loader, the editor, account, prefs and plugin file tasks, the sign-in
A count of asset-table loads	35	Every "land" task, the world gather, UI builders, scripts through a wait task
A count of sibling tasks it started	17	Loaders that fan out or hand off a decode; scripts; interface open
An inline child	25	Boot, the packet task, UI build, the transmit dispatchers
The slice being spent	11	The seven decode and render tasks, world gather, world stage, JIT store, the dat2 loc loader
A trigger	5	Sub-interface open waits on "boot built"; the gather on "maps re-primed"; ground stacks, loc changes and held zone packets on "view rebuilt"
A client cycle	4	Loc merge (start and end cycle); widget icon, inventory icon and sprite fill (retry back-off)
A frame being drawn	3	Boot (five times), and the dat1 and dat2 preloads inside it
Its turn behind an earlier task	1 explicit	A held zone packet waits behind the earlier one for the same zone; every script on the parallel queue also waits behind the script before it
The next frame, polled	1	World stage waits for the renderer to finish baking by yielding once per frame
Nothing	2	Player info exec and static sprites load never suspend
A script is a special case: the VM stops and names what it needs, and the script task starts a wait task for it and joins.

2. Waiting on other tasks: four mechanisms
Inline child. The child runs inside the parent's step, on the parent's queue, one at a time. The parent waits on whatever the child waits on.
Boot awaits the preload, about twelve config loaders, prefs, plugin boot and the UI build.
The packet task awaits the world gather, player info, npc info and the replay keyframe.
Each transmit dispatcher awaits its handler scripts one after another.
Asset-table count. The asker counts any number of keys on one int and parks once. The table starts one load per key on the parallel queue, and two askers of one key share the load.
Siblings with a join. The parent adds tasks to a queue it names and parks on the count.
To the parallel queue: index opens, prefetch waves, music patches and samples, texture and hitsplat sprites, group mounts, script wait tasks.
To the background queue: the seven decode and render tasks.
A job owned by something that is not a task. The world job's gather and stage are counted on a join that the packet pump polls. Nothing is parked for the job's duration.
Outside all four, six paths run one task to its end on the spot, on no queue: the prefs, layout, hotkeys, recent-files and JIT flushes, and CacheProvider_SoundRenderFinish. Widget drag hooks run on a private runner that is drained in place.

3. What runs in the parallel queue
Asset loads. One wrapper task per key with the cache loader inline: 16 dat1 loaders and about 45 dat2 loaders. Five compound loaders also live here: npc body, player transmog, player held items, the reference table and the spotanim spawn.
Land tasks. 26 add sites and about 21 kinds: npc body, sequence bind, projectile and map-anim bodies, ground stacks, interface models, icons, mounts, textures, music install, loc change and merge, held zones, spawns. Each waits for assets, then applies the result if it is still wanted. They are listed by key so a later packet can cancel them, and they are asserted not to hold the frame.
Scripts, in order, holding the frame. Hooks, timers, client triggers, menu ops, plugin calls and the transmit dispatchers. This is the serial lane inside the parallel queue.
Plain file and network tasks. Editor files (8), accounts and sign-in (4), prefs and plugin saves, plugin reads and launches, the JIT pack load and the CS1 evaluation.
Loaders the map editor adds directly, bypassing the asset table (about 28 sites in app_map_editor.c).
4. What runs in the background queue
Ten task kinds, and nothing else:

The world gather, as a job, for the background rebuild and the local load.
The world stage: build units, then the renderer hand-over.
The JIT pack store.
Seven compute children: dat1 ComponentPack decode, dat1 and dat2 sound render, dat2 sound sample decode, music unpack, music decode and world map decode.
The gather mostly waits here. Its loads still run on the parallel queue, and it computes only between waits.

5. What runs to completion in the main queue
Six task kinds, plus scripts a packet starts:

Task	Suspends for
Packet exec, one per packet	Nothing for most packets. Five packet kinds await a child: both rebuilds (when not run as a background job), player info, npc info and the replay keyframe
Boot and title open	Reads, asset counts, inline children and five frame draws
Sub-interface open, move and resync	The "boot built" trigger, then an inline interface open
Slot mount refresh	An inline slot mount
Interface player model	Two asset counts
Npc retype after a varp change	An inline multi-npc resolve
Scripts a packet dispatches	The same waits as any script
While the head is parked, nothing behind it starts and the frame is withheld. The pump settles the parallel queue so the head's loads can land.

Things a new design has to account for
One body, several queues. The world gather runs inline in a packet, or as a background job. Scripts run on main and parallel. Loaders run through the table, inline under boot, or added directly by the editor.
Time checks that never fire. The dat2 loc loader and the inline gather ask whether the slice is spent on queues that are not sliced.
Two waits that are polls. The stage's bake wait and the pump's hold on the world job.
Ordering in three forms. The main queue's FIFO, the script lane's turn wait, and the per-key turn of held zone packets.