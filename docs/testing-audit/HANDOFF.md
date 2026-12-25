# Test audit: handoff (work in progress)

Stopped at step 2 of 7. No test was deleted, added or changed, and no product code was touched.
This folder is scaffolding: remove it before the PR. The deliverable is `docs/TESTING.md`.

## The task

The goal is a suite that fails when VNBox breaks for someone playing a game, and only then. Work on a branch; don't merge.

1. LEARN. Find how the tests run here and in CI, run them all for a baseline. From git history and issues, list the
   15 most recent real bugs, and for each whether a test today would have caught it.
2. JUDGE EACH TEST BY BREAKING THE CODE it covers. If no change makes it fail, it is a suspect. Undo every change.
3. DELETE tests that repeat the code as the expected value; fail only when wording, names or layout change; only check a
   mock; still pass with the code broken; fail for the same reasons as another test. Read each first. Keep or improve
   one that guards a real bug or a contract with another program (such as the hook API chimimouryou uses). Never delete
   a test because it is failing: find out why.
4. WRITE THE MISSING ONES, FAILURES FIRST (`failures-first.md`, written before reading the code). One bad part costs only
   itself, the player is told what was lost, and trying again works. See each new test fail for the expected reason.
5. USE THE REAL THING: real emulator, file system and hooks on small programs and files made for the tests. Fake only
   what we don't own or can't control (network, clock). Never commit files from commercial games.
6. FIX the bugs found, test and fix in the same PR. If a fix is big or changes behaviour, stop and ask.
7. WRITE `docs/TESTING.md` with these rules and a bug from this project as the example; link it from the agent instructions.

Separate commits for deletions, new tests and fixes. Report: what was deleted and why, each new test with its failing
output, bugs found, what is still untested, what couldn't be run. Don't claim a check that wasn't run.

## Baseline (b9c1ac1e, Ubuntu 24.04 in WSL, Node 24, emsdk 5.0.7)

- Pass: every step of `vn-checks.yml`; `testJit -fast` (1017 entries, 0 failed, 303 s with other work running).
- Built, not run: the native C++ tests (`make -C project/linux test`).
- Build interrupted: `jitJspi`. Never started: `testMultiThreadedJit`, the ntsync probes, `testLazyOverlay.mjs`.
- `e2e/run.sh` needs the site and a commercial game, which were not looked for.
- Pass, but not in CI: `boxedwine-net`, `network-gateway`, `testBrowserMouseCoordinates`, `testCanvasFullscreen`,
  `testInternalformatSampleCount`, `testJitCacheVersion`, `testOptimizerCache`, `testOptimizerPipeline`,
  `testWebGLCounters`, `tools/test_*.py`, `project/linux/ui/tests`.

Fail, and not in CI:

| Suite | Why |
| --- | --- |
| `test_build_config.py` (18 failures) | Stale: its fixture doesn't copy the fork's `vnbox-*.mk`, so make stops |
| `testWasmMemoryOrdering.mjs` | Stale: its stub Config has no `cdromISOFiles` |
| `testJitHighMemory.mjs` | Needs the path of a MultiThreadedJit build as an argument |
| `tools/wineTests/tests` (2 failures, 108 errors) | At least partly the machine: no Pillow, no Chrome found. Not fully diagnosed |

## Breaking the code (`mutation-results.txt`)

A sample of one-line changes, so "never failed" means suspect, not useless: check each by hand before deleting.
`L<n>` is the line of the assert in the `.check.mjs`. Changes noticed: shell 125 of 420, lazyfs 139 of 260,
frida-compat 112 of 260, movie 43 of 180, main loop 56 of 111, mouse 52 of 160.
Not done: audio worklet (interrupted), GL shadow, slow GL calls, e2e audio, options, all Python and all C++ tests.

- The mouse tests run each case as ST and MT, and both always failed together.
- Never failed: "a key released before focus is lost is not released again", "JIS keys reach the guest",
  "keys reach later window listeners".
- `boxedwine-shell.test.cjs` loads `lazyfs.js` twice in two of its harnesses (`source` already holds it).

To run: `python3 mutate.py REPO OUT.json --src FILE[:from-to] --n 200 --workers 4 --mode tap|soft|unittest -- CMD`, then
`python3 report.py OUT.json TESTS.txt` (one test name per line). It only edits temporary copies. For `soft`, copy `soft.mjs`
beside the check and make a `<name>.soft.mjs` that imports assert from it. Its temp folder was moved from `/root` to the
system default after the last run; that edit is untested.
A broken line can allocate without end: cap the VM's memory, and don't run it beside a build. Doing both took this PC
down to 1 GB free.

## Likely bugs, from reading only: none is confirmed by a test yet

1. `mountLazyAppJspi` / `lazyfs-worker.js`: one file whose `getFile()` or eager read fails stops the whole game mounting.
2. `mountLazyDisc`: a failed mount stays in `lazyDiscs`, so that disc can't be retried without a reload.
3. `frida-compat.js`: if the `frida=` script fails to load, `loaded` stays false, so hooks and the search added later never attach.
4. `vnbox-movie.js`: if `new AudioContext()` throws in `run`, or a chunk can't be fed, the movie never reports its end and the game waits.
5. `boxedwine-shell.js` / `vnbox-movie.js`: a decoder that failed to load once is never loaded again.
6. `vnbox-movie.js` `feed`: `_malloc` returning 0 is not checked.
7. `createFile`: a disc file that ran out of memory may leave an empty file, which a retry takes for loaded.
8. sab mode `readRun`: a dead worker leaves the page spinning for good (the shipped build is jspi).
9. `trans.send(fn, 'N+')`: if `boxedwineText` throws, the lines aren't cleared and go out again with the next ones.
10. `attach()` in `frida-compat.js` can throw (out of memory) into the emulator's frames; `hosthooks.cpp` doesn't catch it.
11. IDBFS restore: one unreadable record may fail the whole restore and stop the boot. The library's code was not read.

## Next

- The table of 15 bugs is not written. Issues are disabled on GitHub, so use git history and PRs. Start from: 29b7355e, 9106827f, 845b36d3,
  45718b05, fb9b1831, c7fad4bc, 53984c94, 99f27aa3, 4728765e, 6991973b, a4cdc4ec, 20eb25d0, 46f21258, 8b0a104b, c83fdd72.
  Of these, 4728765e and 20eb25d0 changed no test.
- The repo has no CLAUDE.md or AGENTS.md, so step 7 needs one created.
- Finish step 2, then steps 3 to 7.
