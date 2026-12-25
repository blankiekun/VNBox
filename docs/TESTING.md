# Testing VNBox

The suite should fail when VNBox breaks for someone playing a game, and only then.

## Rules

1. **A test names the break it catches.** Say in a comment what the player saw, not what the code does.
2. **See it fail first.** Run a new test without the fix, and check it fails for the reason you expect. For a test of
   working code, break the line it guards, watch it fail, and put the line back.
3. **Failures before features.** For each part ask: what if this one file, line, movie or record is bad? The rule for the
   answer: one bad part costs only itself, the player is told what was lost, and trying again works.
4. **Use the real thing.** The real emulator, file system, decoder and hooks, on small files made for the test. Fake only
   what we can't control: a disk error, the clock, the network. Never commit a file from a commercial game.
5. **Don't write tests that**
   - match source text, wording or names (they fail on a rename and pass on a bug),
   - repeat the code as the expected value,
   - only check a fake,
   - fail for exactly the same reasons as another test.
6. **A failing test is a question.** Find out why before changing or deleting it.
7. **It runs in CI or it goes stale.** Add it to `vn-checks.yml` (seconds, plain Node or Python) or `vn-ci.yml` (needs a
   build or a browser).

## Example: one locked file stopped the whole game

`mountLazyAppJspi` in `lazyfs.js` opened a game's files with `Promise.all`. If a single `getFile()` failed, the promise
failed, and the player got "Unable to open the game folder" for one file the game might never have read. The file system
check passed: its fake files always opened.

The test (`testLazyOverlay.mjs`) uses a real browser's private file system with five small files. It makes one file refuse to
open, one refuse to be read ahead, and one subfolder refuse to be listed. Without the fix:

    actual: "not mounted: NotFoundError: torn"

With it the other files mount, the message names the two that are missing, and the file that only failed its early read is
read when the game asks for it.

## What runs where

| Where | What |
| --- | --- |
| `vn-checks.yml` | Page code, main loop, input, audio worklet, text hooks, Wine build scripts. Runs in seconds |
| `vn-ci.yml` testjit, testmtjit | CPU, JIT, kernel and X11 tests in `source/test`, under Node |
| `vn-ci.yml` ntsync-selftest | Real guest programs on the native build |
| `vn-ci.yml` jitjspi | Builds what we ship, then `testLazyOverlay.mjs` (folder, saves, zips) and `testMovie.mjs` in Chromium and Firefox |
| `project/emscripten/e2e` | A whole game in a browser, by hand: needs the site and a game |

To run the browser tests here, build `jitJspi`, install Playwright somewhere, and:

    PLAYWRIGHT=/path/to/folder node project/emscripten/testLazyOverlay.mjs chromium
    PLAYWRIGHT=/path/to/folder node project/emscripten/testMovie.mjs firefox

## Not covered

- Anything that needs Wine running: window sizes, fonts, DirectSound and the patches in `vn/wine`, apart from the mixer.
- WebGL on a real GPU.
- A saved record the browser can't read back. The boot stops on purpose, so the saves that are left can't be overwritten.
