# Test speed: audit and proposals

Measured 2026-12-21 on the `markers` tip (e78fb18), WSL2, 24 cores, GCC 11,
Qt 6.2, Unix Makefiles, `-j24`. Decomp source `~/pokeemerald`, songs.mk fork
`~/teamaqua-pokeemerald`. Raw per-harness numbers: `baseline-normal.tsv`,
`baseline-asan.tsv`.

Status: proposals 1 to 4 are implemented (`tools/run_checks.sh`, the
`PORYDAW_ASAN` flags in `CMakeLists.txt`). Proposal 5 is not. The selftest
load sensitivity noted below was a real Pause race in the app, since fixed.
The numbers in this document are the measurements taken before that work.

## Part 1: what exists today

### Inventory

| Layer | What | Where it runs |
|---|---|---|
| In-binary harnesses | 39 `--*check` flags on the shipping `porydaw` binary (40 invocations: `--exportcheck` runs twice). 42 source files, about 59,000 lines, 40 % of `src/`. | `tools/run_checks.sh`, locally (normal and ASAN builds) and in CI (ASAN only) |
| ctest | 3 tests in a separate `porydaw_themechecks` binary: theme, font, dark base | CI (ASAN job); locally only if someone runs `ctest` |
| Static checks | `tools/format.sh --check` (clang-format 22), `gen_scripting_docs.py --check` | CI `format` job; the docs check also runs inside `run_checks.sh` |
| CI build matrix | Release build on Linux, Windows, macOS. Compiles only, runs no tests. | every push to main and every PR |
| CI `asan-checks` | ASAN build, full sweep on vanilla pokeemerald, then ctest. Linux only. No mkcheck (needs a fork), no samplecheck corpus pass. | every push to main and every PR |

There is no unit-test framework. Every check is an end-to-end or
component-level routine compiled into the app, most of them as `MainWindow`
member functions driving real widgets offscreen.

`run_checks.sh` runs the harnesses strictly one after another. Each
project-based harness gets a fresh `cp -r` of the whole decomp checkout
(329 MB, 27,500 files, of which the ROM build output is 200 MB).

### How long it takes

Builds:

| | Normal (Release) | ASAN (RelWithDebInfo, `-O2 -g`) |
|---|---|---|
| Cold build | 35 s | 114 s |
| Relink only | 1.7 s | 3.7 s |
| Edit one harness file (`reccheck.cpp`) | 7.4 s | 45.7 s |
| Edit `songview.cpp` | 9.7 s | 35.4 s |
| Edit `mainwindow.cpp` | 7.9 s | 24.9 s |
| Edit `mainwindow.h` | 17.5 s | 76.8 s |
| Edit `songview.h` or `songdocument.h` | 22 s | 85 s |

Sweeps (`run_checks.sh` equivalent, all harnesses passed):

| | Normal | ASAN |
|---|---|---|
| Total wall time | 144 s | 190 s |
| Copying project trees | 55 s | 44 s |
| Running harnesses | 86 s | 143 s |
| of which CPU time | 40 s | 98 s |
| of which waiting on the wall clock | 46 s | 45 s |

The ten slowest harnesses (run time only, seconds):

| Harness | Normal | ASAN | Why |
|---|---|---|---|
| draftcheck | 13.4 | 42.7 | fingerprints the whole project tree at 35 call sites (27,500 files each time) |
| midicheck | 11.9 | 10.6 | about 10 s of real-time waiting |
| scriptcheck | 9.7 | 14.8 | watchdog timeouts and event-loop waits |
| reccheck | 8.6 | 9.3 | real-time recording passes |
| selftest | 5.3 | 6.0 | plays for 3 s of wall clock |
| transportcheck | 5.3 | 5.3 | one 5.3 s real-time wait |
| markercheck | 5.1 | 6.5 | CPU |
| roundtrip | 4.2 | 7.4 | CPU (every song through mid2agb) |
| cpuprofilecheck | 3.1 | 4.2 | waits |
| vgsavecheck | 1.4 | 7.9 | CPU |

The other 30 are under 3 s each on the normal build, and 24 of the 43 entries
finish in under half a second.

### What one validation pass costs

The current ritual is: build normal, sweep, build ASAN, sweep.

| Edit | Normal build | Sweep | ASAN build | Sweep | Total |
|---|---|---|---|---|---|
| A `.cpp` (e.g. `songview.cpp`) | 10 s | 144 s | 35 s | 190 s | about 6.3 min |
| A widely included header | 22 s | 144 s | 85 s | 190 s | about 7.3 min |

### Where the time goes

1. **Serial execution.** 24 cores, one harness at a time. Half of the
   normal sweep's run time is harnesses sleeping on real-time waits while
   every core is idle.
2. **Tree copies on disk.** A third of the normal sweep is `cp -r` of a
   329 MB tree, 28 times, 200 MB of which is ROM build output no harness
   reads. (CI clones fresh, so CI never copies that part.)
3. **ASAN compile flags.** `-O2 -g` makes GCC's variable-tracking pass choke
   on the multi-thousand-line harness functions (it prints "variable tracking
   size limit exceeded" and retries). One harness file takes 46 s to compile.
4. **draftcheck's tree fingerprint.** A legitimate "nothing was written into
   the project" assertion, but it walks graphics, tilesets and build output
   35 times; under ASAN that is 36 s of CPU.

### Other things the audit turned up

- **No per-harness timeout.** A harness that hits a modal dialog or falls
  through to the GUI hangs the sweep forever. This happened during the audit:
  `--vgsavecheck` hung for ten minutes on a tree without `data/*.s`.
- **Leaked scratch trees.** A killed sweep never runs its cleanup trap.
  `/tmp` holds 25 `tmp.*` directories from October sweeps, several of them
  over 800 MB each. I left them alone.
- **selftest is sensitive to CPU load.** Its paused-playhead reconciliation
  check failed twice during parallel experiments (once at 24 jobs, once at 8
  jobs on an ASAN build) and never when run alone.
- **Harnesses dominate header rebuilds.** 16 of the 18 files that include
  `mainwindow.h` are harnesses, and that header changed 45 times since
  October.
- **ctest is easy to forget locally.** The theme and font checks are not part
  of `run_checks.sh`.

## Part 2: proposals

Ordered by payoff. Each keeps every harness and every assertion.

### 1. Run harnesses in parallel on RAM-backed scratch (largest win)

Each harness already gets its own scratch tree and its own `QTemporaryDir`
for settings, so they do not share state. Change `run_checks.sh` to run N at
a time, put scratch trees under `/dev/shm` when it exists, and skip the ROM
build output (`build/`, `*.elf`, `*.gba`, `*.map`) when copying.

| | Today | Parallel, 8 jobs, `/dev/shm` |
|---|---|---|
| Normal sweep | 144 s | 11 to 13 s (4 runs, all pass) |
| ASAN sweep | 190 s | 33 to 36 s (2 runs, all pass) |

Notes from the experiments:

- Parallel on the regular disk is not enough: bundlecheck went from 2 s to
  51 s from I/O contention with the tree copies. `/dev/shm` removes that.
- 8 jobs is as fast as 24. The floor is the single slowest harness
  (scriptcheck at 12 s normal, draftcheck at 32 s ASAN).
- selftest needs to run outside the parallel phase (see the flake above).
  Running it alone afterwards adds about 6 s. Not yet measured as a combined
  run.
- `/dev/shm` is Linux only; macOS and Windows would fall back to the normal
  temp directory and still get the parallelism.

### 2. Build the ASAN tree with `-O1 -g1`

| | `-O2 -g` (today) | `-O1 -g1` |
|---|---|---|
| Cold build | 114 s | 44 s |
| Edit one harness file | 46 s | 11 s |
| Edit `songview.cpp` | 35 s | 14 s |
| Edit `mainwindow.h` | 77 s | 25 s |
| Parallel sweep run time | 33 to 36 s | 34 to 38 s |
| Binary size | 215 MB | 67 MB |

ASAN instruments the same memory accesses at any optimization level, and
`-g1` keeps function names and line numbers in ASAN stack traces. What is
lost is local-variable inspection in a debugger on that build. `-O0` was no
better overall (harness files compile faster, sweeps run slower).

### 3. Add a per-harness timeout and reliable cleanup

`timeout 240` around each harness turns a hang into a named failure, and
cleaning stale scratch roots at startup stops the `/tmp` leak. This is a
capability gain, not a speed-up, and it is nearly free to add alongside
proposal 1.

### 4. Add harness selection and name the tiers

`run_checks.sh --only rollcheck,velcheck` (reusing the script's scratch
handling) makes the inner loop "build normal, run the two harnesses that
cover what I touched": about 10 to 25 s in total. Suggested tiers:

| Tier | When | What | Time after 1 to 3 |
|---|---|---|---|
| Inner loop | every edit | normal build + selected harnesses | 10 to 25 s |
| Pre-commit | before each commit | normal build + full parallel sweep + ctest | 25 to 35 s |
| Pre-push | before push or merge | ASAN build + full parallel sweep + ctest | 50 to 75 s |
| CI | every push and PR | unchanged, and faster with the same script | |

Folding the three ctest checks into `run_checks.sh` (under 0.5 s) closes the
"forgot ctest" gap.

### 5. Optional: a music-only fixture tree

Copying only `sound/`, `include/`, `src/`, `data/*.s`, `tools/mid2agb` and
the top-level files (70 MB, 3,300 files) instead of the whole checkout:

| | Proposal 1 | Proposal 1 + slim fixture |
|---|---|---|
| Normal sweep | 11 to 13 s | 9.8 s |
| ASAN sweep (`-O1 -g1`) | 34 to 38 s | 19 s |

All 40 harnesses passed, and their logs match the full-tree run apart from
timing figures and one hash-ordering difference in vgcheck. The risk is that
a future harness needs a path the fixture leaves out and fails or hangs in a
confusing way, so this one is a judgement call. The alternative that keeps
the full tree is to make draftcheck's fingerprint cheaper.

### Combined effect on one validation pass

| Edit | Today | With 1 + 2 | With 1 + 2 + 5 |
|---|---|---|---|
| A `.cpp` | 6.3 min | about 1.2 min | about 55 s |
| A widely included header | 7.3 min | about 1.6 min | about 1.3 min |

### Looked at and not recommended now

- **ccache, Ninja, mold.** None are installed. Links take 2 to 4 s and a
  no-op make takes 0.3 s, so the gain is small next to proposals 1 and 2.
- **Dropping the normal-build sweep in favour of ASAN only.** After
  proposal 1 it costs 13 s and it is the configuration that ships.
- **Trimming the real-time waits** in midicheck, transportcheck and
  selftest. Parallel execution already hides them.
- **Moving harness code out of `MainWindow` and the shipping binary.** It
  would cut header-edit rebuilds, but it is a large structural change.

### Not verified

- Flakiness is sampled on 6 normal and 6 ASAN parallel runs only.
- Nothing was run on Windows, macOS or a 4-core CI runner.
- The `-O1 -g1` selftest flake (1 of 2 parallel runs) was not separated from
  the load-sensitivity flake seen on the normal build.
