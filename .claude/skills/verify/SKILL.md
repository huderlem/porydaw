---
name: verify
description: Build porydaw and observe changes at runtime — in-binary harnesses plus offscreen widget driving.
---

# Verifying porydaw changes

## Build

```bash
cmake --build build -j"$(nproc)"
```

## In-binary harnesses (the repo's convention)

Model/engine changes are covered by `--*check` flags on the main binary
(see `src/main.cpp` for the full list and required args — every flag needs
ALL of its args). They write into the project, so always run against a
**fresh scratch copy** of a decomp project.

Find a decomp project to copy, in this order:

1. `$PORYDAW_TEST_PROJECT` if set.
2. An existing checkout of pokeemerald/pokefirered/pokeruby near this repo
   (check siblings of the repo and `~`; it's a decomp project if it has
   `sound/song_table.inc`). Prefer a vanilla checkout over forks/hacks
   unless the change under test targets a specific fork.
3. Otherwise shallow-clone one:
   `git clone --depth 1 https://github.com/pret/pokeemerald "$(mktemp -d)/pokeemerald"`
   (no ROM build needed — the harnesses only read the source tree).

```bash
SCRATCH=$(mktemp -d)/scratch
cp -r "$DECOMP_PROJECT/." "$SCRATCH"
QT_QPA_PLATFORM=offscreen ./build/porydaw --vgcheck "$SCRATCH" mus_abandoned_ship
```

`QT_QPA_PLATFORM=offscreen` is required when there's no display
(WSL/CI/headless); it's harmless otherwise. Song labels come from
`sound/song_table.inc`. `sound/songs/midi/midi.cfg` is CRLF — keep
byte-conservative edits. (`mus_abandoned_ship` is a vanilla pokeemerald
label — pick a label from the project's own `song_table.inc` if using a
different project.)

## Full sweep + AddressSanitizer

`tools/run_checks.sh` runs EVERY harness against fresh scratches — use it
instead of hand-running flags:

```bash
tools/run_checks.sh build/porydaw "$DECOMP_PROJECT" [songsmk-fork]
```

The third argument is a songs.mk-only fork checkout for `--mkcheck`
(skipped with a note if omitted); `PORYDAW_SAMPLE_CORPUS=<built tree>`
adds samplecheck's corpus pass. The sweep also runs the generated-docs check
and the theme/font checks (`porydaw_themechecks`, the CTest tests) when that
binary sits beside porydaw, so a separate `ctest` run is not needed.

How it runs: each project-based harness gets its own fresh copy of the
checkout (minus `.git`, `build/` and `*.elf *.gba *.map *.sav`); base-less
ones get a scratch path that doesn't exist yet instead of a copy. Every
harness has its own log; several run at once, longest first; load-sensitive harnesses (`selftest`) run alone
afterwards. Scratch goes on `/dev/shm` when it has room. A full sweep takes
about 20 s on the normal build and 45 s on the ASAN build (24-core WSL2;
the floor is the slowest single harness, so more cores barely help).

Options (`tools/run_checks.sh --help`):

- `--only rollcheck,velcheck` — run just those harnesses (names as printed
  in reports; `--list` prints them all). Bases nobody selected aren't copied.
- `-j N` / `PORYDAW_CHECK_JOBS` — harnesses at once (default min(cores, 8));
  `-j 1` runs them one by one.
- `PORYDAW_CHECK_TIMEOUT` — seconds per harness (default 600); a hang is
  reported as `FAIL: name (timed out after N s)`.
- `PORYDAW_CHECK_TMP` — parent dir for scratch copies instead of `/dev/shm`.

Each harness reports `ok: name — <last log line>  [secs]` or a `FAIL:` block
(its `FAIL:` lines, then its last 40 log lines); the last line is
`run_checks: PASS ...` or `run_checks: FAIL (N): names`, exit 1 on failure.
Skipped harnesses are named on the PASS line (`run_checks: PASS (all
harnesses; skipped: mkcheck)`); with `--only`, naming a harness that can't
run here (mkcheck without a fork, a theme check without
`porydaw_themechecks`) is an error (exit 2). Ctrl-C kills the running
harnesses and removes the scratch root. After a kill -9 the next run removes
the stale `porydaw-checks.*` root, but the orphaned harnesses run on until
they finish or hit their timeout.

### Tiers

| When | What |
|---|---|
| Inner loop (every edit) | normal build + `--only` the harnesses covering what you touched |
| Before each commit | normal build + full sweep |
| Before push / merge | ASAN build + full sweep (CI's `asan-checks` job runs the same) |

For memory-bug detection (use-after-free from mid-event widget rebuilds
passes SILENTLY in a normal build), run the sweep on the ASAN build:

```bash
cmake -B build-asan -DPORYDAW_ASAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-asan -j"$(nproc)"
tools/run_checks.sh build-asan/porydaw "$DECOMP_PROJECT"
```

The ASAN build compiles C++ at `-O1 -g1` for every build type but Debug (fast to
compile; ASAN traces keep function names and line numbers; local variables
are not inspectable in a debugger there). The script defaults
`ASAN_OPTIONS=detect_leaks=0` (Qt's process-lifetime allocations drown real
leaks); the theme/font checks are leak-clean and keep the caller's
`ASAN_OPTIONS`, so leak detection stays on for them by default.

## Driving a widget the harnesses don't cover

Pattern (used for the voicegroup browser's editor panel): a standalone
CMake project in a scratch dir that compiles the widget's .cpp files from
this repo directly, links `Qt6::Widgets Qt6::Test` plus a static lib built
from `external/poryaaaa/plugin/*.c`, instantiates the widget offscreen,
drives it with QTest key events / combo popups, asserts on the source
model, and saves `widget.grab().toImage()` as evidence. Include dirs:
`src`, `external/poryaaaa/plugin`, `external/poryaaaa/third_party`;
`CMAKE_AUTOMOC ON`. Find private child widgets via `findChildren` +
tooltips/item text, not member access.

For a rendered-view smoke test of a song, `--viewcheck <root> [song shot.png]`
already saves a SongView screenshot.
