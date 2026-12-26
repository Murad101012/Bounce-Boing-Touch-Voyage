# Working rules for this project

## PS Vita target

Read [docs/vita.md](docs/vita.md) for the portable C inputs and boot checks.
Run `python3 tools/armlift/test_vita.py` to compare the on-device loader
against SIS extraction and verify the Russian tables on warm boot. The same command
runs test_vita_memory.c against simulated VRAM pool sizes.
The VPK build calls `python3 tools/armlift/vita_ru.py build/vita/ru_strings.h`.
See docs/vita.md for regenerating the Cyrillic strips with vita_font.c.
Run `tools/build_vita.sh` to build and verify the VPK.
Keep game data, cache files and build products out of Vita commits.

Read this before starting. It records the decisions the user has made
and the habits that keep the work moving.

## Current strategy (2026-10-30)

The active path is **static ARM32 recompilation plus HLE**, not manual repair
of the decompiled corpus. The master plan is [`PLAN.md`](PLAN.md); the detailed
plan is [`docs/plan/`](docs/plan/README.md). The old manual plan is archived at
[`docs/plan/archive/manual-decomp-plan.md`](docs/plan/archive/manual-decomp-plan.md)
and [`docs/porting-playbook.md`](docs/porting-playbook.md) is marked legacy.

Do not resume per-function decompiled-C repair as the main strategy. The
decompiled corpus, RTTI, import map and manual harness remain inputs/evidence
for the recompiler and fallback.

P0 is approved and P1 passed on 2026-10-30. The active work is P2, the
boot-path lift. Evidence is in
[`docs/plan/p1-evidence.md`](docs/plan/p1-evidence.md) and
[`docs/plan/p2-evidence.md`](docs/plan/p2-evidence.md).

## Automate repeated work first

If a repeated manual step can be removed, made deterministic, or made
self-checking by a small script or program, build that helper before
continuing the manual work. Put it under `tools/armlift/` and add the
command to this file when it becomes part of the normal workflow.
Examples: incremental relink, loader assertions, trace diffing, import
contracts. Prefer a tiny helper over another paragraph of instructions.

## Committing is the assistant's job

**Commit your own work. The user does not commit, and does not want
to be asked to.**

Commit after every working increment - including increments that are
only half finished, as long as the tree builds. The point is a safety
net: if a change turns out to be wrong, `git log` and `git checkout`
let you go back to the last known-good state in one command. That is
much harder to do with an hour of uncommitted work on the tree.

Rules:

* Commit the whole working tree (`git add -A`). The user's own
  changes and the assistant's changes go in together. A partial commit
  is a worse safety net than none, because it splits the tree into a
  state that was never tested.
* Write a message that says **what changed and why**, in the past
  tense, and mention the reasoning when it is not obvious. A future
  session has to be able to tell from the log alone why a decision was
  taken.
* Do not amend, rebase, force-push or rewrite published history.
  Commit forward instead, so every state that ever worked is still
  reachable.
* When a change turns out to be wrong, add a new commit that undoes
  it. Do not rewrite the past.
* Say plainly in the summary that the work is committed, and give the
  commit subject. Do not describe the tree as "uncommitted" as if that
  were a state the user needed to act on.

## Document behaviour as you go

The repository is the only durable memory; the chat history is not.
Whenever work reveals how a function, global, vtable slot, import ordinal,
file format, harness path, or crash behaves, write it down before moving on.
That includes dead ends and disproved guesses: they prevent the next session
from repeating them.

Rules:

* Update the relevant file under `docs/` (and `PLAN.md` when the stage or
  blocker changes). `docs/porting-playbook.md` is the running handoff for
  current boot state, active blockers, calling-convention traps, and debug
  recipes.
* Record the observable behaviour, not just the patch: what the machine code
  does, what the decompiler got wrong, the evidence (address, log, GDB
  output), and what would tell you the fix failed.
* Correct wrong documentation in place, with a date and the new evidence.
  Do not leave two contradictory claims in different files.
* Prefer a short concrete note over a long narrative. Put current state in
  the playbook and durable format/API details in `docs/formats/` or
  `docs/port-organs.md`.
* Assume the next assistant has none of this conversation and needs to know
  why a change was made as well as what changed.

## The decisions the user has made

* **No beautification, no renaming pass.** The corpus keeps the
  decompiler's names (`FUN_00069cc8`, `DAT_00400234`, `PTR_...`). A
  rename is a change with no payoff here, and it destroys the link
  between the port's source and the image it came from.
* **The online features come out.** The Arena client and the NAF/ngi
  family are not ported. As it turns out the game's import table
  never links them - `ArenaEnv` in the import table is a maths
  helper, not the client - so removing the online side costs no work
  on the platform libraries.
* **Local multiplayer stays a draft.** Singleplayer is the target.
  Leave the draft alone rather than polishing it.
* **Never work in `/tmp`.** Use the project's own `tmp/`, which is in
  `.gitignore`. `/tmp` is shared with everything else on the machine
  and gets cleaned out from under you.
* **The user can test builds.** They will run them. Say what a build
  is expected to do, and what a failure would look like, so a report
  back is useful.
* **Say when web research is needed** rather than guessing, and
  especially when a reference binary or a data file would settle a
  question that is currently being reasoned about.

## Where things are

* `PLAN.md` - the current strategy, milestones and links.
* `docs/plan/` - the detailed static-recompilation plan (architecture,
  lifter, graphics, workflow, tooling, layout, risks).
* `docs/plan/archive/manual-decomp-plan.md` - the superseded manual plan.
* `docs/port-organs.md` - the platform surface and which organs are done.
* `docs/porting-playbook.md` - legacy manual-path boot state, blockers,
  function/ABI traps, and debug workflow. Read it for evidence, not as the
  active work queue.
* `docs/port-surface.md` - what the game imports from outside itself.
* `docs/formats/` - the file formats and renderer/platform notes.

## The commands

* `make legacy` - compile the decompiled corpus to C. 2,057 files.
* `make port-link` - link the corpus with the organs. The unresolved
  symbols are the work list.
* `make harness` - build the plugin harness (`build/harness`).
* `make boot` - build the full startup harness (`build/boot-harness`).
* `make port` - build the SDL2 host.
* `tools/armlift/build.sh` - regenerate and compile the lifted game, link the
  smoke harness, and run the P1 differential checks. Needs `tmp/unicorn-venv`.
  Set `SCAN_THUMB=1` for the P2 discovery pass.
* `tools/armlift/dev.sh clean|instrument|relink|check-loader|trace|verify` -
  normal workflow wrapper. `instrument` restores loader debug prints after a
  clean build; `relink` recompiles changed generated C before linking;
  `check-loader` asserts the loader milestones; `trace` captures HLE/function
  events for `trace_diff.py`.
* `tools/armlift/trace_diff.py old.log new.log` - first-divergence diff of
  two harness traces.
* `make -C . armlift` is not wired yet; use the scripts directly.

The plugin harness drives one game function at a time:
`NGA_ASSETS=build/sis-game ./build/harness` runs the game's own plugin
bootstrap and asks the port's file system for an asset.  Startup work uses
the boot harness instead:

```sh
NGA_ASSETS=build/sis-game NGA_BOOT_MS=3000 timeout 40 ./build/boot-harness
```

It boots the real game path until the current blocker.  Read the last
lines of the run log, then reproduce under GDB; the exact command and
breakpoint caveats are in `docs/porting-playbook.md`.

## What the decompiler gets wrong

The corpus is good enough to run, but it has several recurring shapes of
error, and they are worth recognising on sight:

1. **A lost argument.** A function that passes an object through `r0`
   and returns `r0` unchanged has its parameter dropped, because the
   decompiler cannot see that `r0` survives the call. The corpus
   then reads the return value as a fresh allocation. The machine
   code is the ground truth: read it, do not guess.
2. **A lost type.** A variable the game uses as a pointer is declared
   as a word, so `ptr + 0x1a4` becomes integer arithmetic and the
   code reads the wrong place.
3. **An unresolved import.** A thunk that jumps through the import
   address table is emitted as a body that calls address 0xdd. The
   ordinal behind it is in the image's import table, and the function
   behind the ordinal is identified from how the corpus calls it.
4. **A vector element constructor with the wrong convention.** The ARM
   helper `drtaeabi#146` (`__aeabi_vec_new3`) expects an in-place element
   constructor, while the port's constructor convention allocates and
   returns a new object.  Uninitialised vector elements usually mean this
   mismatch, not a bad copy routine.
5. **A vtable entry inside a merged function.** RTTI can identify a slot
   whose address lies in the middle of a Ghidra function (AttractionScene
   slot 2 is an eight-byte setter).  Check `rtti.json` and the raw bytes;
   do not dismiss it as unresolved or overwrite the merged function.

## The things that are easy to get wrong

* The game does **not** use 16.16 fixed point. It is IEEE-754 single
  precision, with every floating point operation delegated to the
  platform libraries - the game itself has no floating point
  instructions. (The 16.16 is the N-Gage **1.0** SDK.)
* The game renders at **176x208 in RGB565**, because that is the
  phone's panel and the game's own blitters produce 16-bit pixels.
  The monitor is RGB32 and the host converts; upscaling is
  presentation, and it is integer-scaled so the picture stays on the
  device's exact pixel grid.
* The vtables in the image hold **absolute addresses**. The port has
  to rebuild them with its own, or every virtual call jumps to
  nothing. The same goes for the tables of function pointers hidden
  inside the code section.
* The phone's libc is **not** the ROM's libc, so the reference export
  list does not apply to it.
