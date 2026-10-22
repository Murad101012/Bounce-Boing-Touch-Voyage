# Working rules for this project

Read this before starting. It records the decisions the user has made
and the habits that keep the work moving.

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

* `PLAN.md` - the shape of the work and where it stands.
* `docs/port-organs.md` - the list of things the port has to provide,
  and which are done.
* `docs/port-surface.md` - what the game imports from outside itself.
* `docs/formats/` - the file formats.

## The commands

* `make legacy` - compile the decompiled corpus to C. 2,057 files.
* `make port-link` - link the corpus with the organs. The unresolved
  symbols are the work list.
* `make harness` - build the plugin harness.
* `make port` - build the SDL2 host.

The harness is the tool for driving one game function at a time
without the whole operating system in place. `NGA_ASSETS=build/sis-game
./build/harness` runs the game's own plugin bootstrap and asks the
port's file system for an asset.

## What the decompiler gets wrong

The corpus is good enough to run, but it has three recurring shapes of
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
