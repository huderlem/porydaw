#!/usr/bin/env bash
# Run every porydaw --*check harness (plus the generated-docs check and the
# porydaw_themechecks theme/font checks) against fresh scratch copies of a
# decomp project. The harnesses write into the project, so each one gets a
# brand-new copy of its own. Point it at an ASAN build (-DPORYDAW_ASAN=ON) to
# turn silent memory bugs into aborts with stack traces.
#
# usage: tools/run_checks.sh [options] <porydaw-binary> <decomp-checkout> [songsmk-fork]
#
#   <decomp-checkout>  a pokeemerald checkout; savecheck/onboardcheck/
#                      roundtrip/markercheck also want tools/mid2agb/mid2agb
#                      built in it
#   [songsmk-fork]     a songs.mk-only (pre-midi.cfg) fork checkout for
#                      --mkcheck, which refuses midi.cfg projects by design;
#                      omitted -> mkcheck is skipped (and says so)
#
# options (see --help): -j/--jobs N, --only name[,name...], --list
#
# How a sweep runs:
#   - The checkout is copied once into a scratch root (minus the top-level
#     .git, build/ and ROM build output: *.elf *.gba *.map *.sav, which no
#     harness reads), then every harness gets its own copy of that base and
#     its own log, N harnesses at a time, longest first.
#   - A few load-sensitive harnesses (SERIAL_NAMES below) run afterwards, one
#     at a time, with nothing else running.
#   - The scratch root lives on /dev/shm when it has room (RAM: parallel
#     copies on disk contend badly for I/O), else in the normal temp dir.
#   - Every harness runs under a timeout, so a hang (a modal dialog, a
#     --*check flag missing an argument falling through to the GUI) becomes
#     a named failure instead of a stuck sweep.
#   - Scratch roots are named porydaw-checks.XXXXXX and carry a pid file; a
#     later run deletes roots whose owning sweep is gone (killed with -9,
#     say). Ctrl-C / TERM kills the running harnesses and cleans up.
#
# env: PORYDAW_SAMPLE_CORPUS  a BUILT decomp tree (with generated sample
#      .bin files) for samplecheck's corpus pass; omitted -> self-contained
#      samplecheck only.
#      PORYDAW_CHECK_JOBS     parallel harnesses (default: min(cores, 8)).
#      PORYDAW_CHECK_TIMEOUT  seconds per harness (default 600).
#      PORYDAW_CHECK_TMP      parent directory for the scratch root
#                             (default: /dev/shm on Linux if it has room,
#                             else $TMPDIR or /tmp).
#      ASAN_OPTIONS defaults to detect_leaks=0 (Qt's process-lifetime
#      allocations drown real leaks in noise); the theme/font checks are
#      leak-clean and keep the caller's ASAN_OPTIONS (leaks on by default).
#
# Must stay runnable by bash 3.2 (macOS) and Git-Bash/MSYS: no wait -n, no
# associative arrays, no mapfile, and empty arrays expand via ${a[@]+...}.
set -u

# ---- timing ---------------------------------------------------------------

now_ms() {
    local t
    if [ -n "${EPOCHREALTIME:-}" ]; then # bash 5
        t=${EPOCHREALTIME//[!0-9]/}
        echo $((t / 1000))
        return
    fi
    t=$(date +%s%N 2>/dev/null)
    case "$t" in
    '' | *[!0-9]*) echo $(($(date +%s) * 1000)) ;; # BSD date: whole seconds
    *) echo $((t / 1000000)) ;;
    esac
}
fmt_s() { printf '%d.%d' $(($1 / 1000)) $((($1 % 1000) / 100)); }

SWEEP_T0=$(now_ms)

# ---- the harness table ----------------------------------------------------

# Parallel-phase launch order: the long poles first so they start early and
# the short ones fill in around them.
PARALLEL_NAMES="draftcheck scriptcheck midicheck reccheck roundtrip
vgsavecheck markercheck transportcheck cpuprofilecheck gen_scripting_docs
editcheck noteidcheck viewcheck savecheck onboardcheck vgcheck
exportcheck-loop exportcheck-tail sessioncheck tabcheck eventviewcheck
rollcheck velcheck vkeycheck cpucheck loopcheck chordcheck ignorecheck
bundlecheck primecheck xcmdcheck smfcheck metrocheck audiocheck keymapcheck
settingscheck velmodelcheck polycheck samplecheck mkcheck themecheck
fontcheck darkbasecheck"

# Load-sensitive harnesses: run one at a time AFTER the parallel phase, with
# nothing else running. selftest's paused-playhead reconciliation check
# compares the playhead against wall-clock playback and has failed under
# parallel CPU load (never when run alone).
SERIAL_NAMES="selftest"

# spec NAME: sets SPEC_KIND (bin = porydaw, theme = porydaw_themechecks,
# py = gen_scripting_docs.py), SPEC_BASE (base, forkbase, or - for none) and
# SPEC_ARGS. SCRATCH in SPEC_ARGS becomes the harness's own scratch path: a
# fresh copy of SPEC_BASE, or a path that does not exist when SPEC_BASE is -.
# Every --*check flag needs ALL of its arguments; with too few the binary
# silently launches the full GUI instead.
spec() {
    SPEC_KIND=bin
    SPEC_BASE=base
    SPEC_ARGS=()
    case "$1" in
    gen_scripting_docs) SPEC_KIND=py; SPEC_BASE=-; SPEC_ARGS=(--check) ;;
    roundtrip) SPEC_ARGS=(--roundtrip SCRATCH ${MID2AGB_ARGS[@]+"${MID2AGB_ARGS[@]}"}) ;;
    editcheck) SPEC_ARGS=(--editcheck SCRATCH) ;;
    noteidcheck) SPEC_ARGS=(--noteidcheck SCRATCH) ;;
    viewcheck) SPEC_ARGS=(--viewcheck SCRATCH) ;;
    selftest) SPEC_ARGS=(--selftest SCRATCH mus_littleroot) ;;
    savecheck) SPEC_ARGS=(--savecheck SCRATCH mus_abandoned_ship ${MID2AGB_ARGS[@]+"${MID2AGB_ARGS[@]}"}) ;;
    onboardcheck) SPEC_ARGS=(--onboardcheck SCRATCH ${MID2AGB_ARGS[@]+"${MID2AGB_ARGS[@]}"}) ;;
    vgcheck) SPEC_ARGS=(--vgcheck SCRATCH mus_b_factory) ;;
    vgsavecheck) SPEC_ARGS=(--vgsavecheck SCRATCH mus_abandoned_ship) ;;
    exportcheck-loop) SPEC_ARGS=(--exportcheck SCRATCH mus_abandoned_ship) ;;
    exportcheck-tail) SPEC_ARGS=(--exportcheck SCRATCH mus_obtain_item) ;;
    sessioncheck) SPEC_ARGS=(--sessioncheck SCRATCH mus_abandoned_ship) ;;
    tabcheck) SPEC_ARGS=(--tabcheck SCRATCH mus_abandoned_ship mus_petalburg) ;;
    draftcheck) SPEC_ARGS=(--draftcheck SCRATCH) ;;
    eventviewcheck) SPEC_ARGS=(--eventviewcheck SCRATCH) ;;
    rollcheck) SPEC_ARGS=(--rollcheck SCRATCH mus_abandoned_ship) ;;
    velcheck) SPEC_ARGS=(--velcheck SCRATCH mus_abandoned_ship) ;;
    midicheck) SPEC_ARGS=(--midicheck SCRATCH mus_abandoned_ship) ;;
    vkeycheck) SPEC_ARGS=(--vkeycheck SCRATCH mus_abandoned_ship) ;;
    reccheck) SPEC_ARGS=(--reccheck SCRATCH mus_abandoned_ship) ;;
    cpucheck) SPEC_ARGS=(--cpucheck SCRATCH mus_abandoned_ship) ;;
    cpuprofilecheck) SPEC_ARGS=(--cpuprofilecheck SCRATCH mus_abandoned_ship) ;;
    markercheck) SPEC_ARGS=(--markercheck SCRATCH mus_abandoned_ship ${MID2AGB_ARGS[@]+"${MID2AGB_ARGS[@]}"}) ;;
    loopcheck) SPEC_BASE=-; SPEC_ARGS=(--loopcheck) ;;
    chordcheck) SPEC_BASE=-; SPEC_ARGS=(--chordcheck) ;;
    ignorecheck) SPEC_BASE=-; SPEC_ARGS=(--ignorecheck SCRATCH) ;;
    bundlecheck) SPEC_BASE=-; SPEC_ARGS=(--bundlecheck SCRATCH) ;;
    primecheck) SPEC_BASE=-; SPEC_ARGS=(--primecheck) ;;
    xcmdcheck) SPEC_BASE=-; SPEC_ARGS=(--xcmdcheck) ;;
    smfcheck) SPEC_BASE=-; SPEC_ARGS=(--smfcheck) ;;
    transportcheck) SPEC_BASE=-; SPEC_ARGS=(--transportcheck) ;;
    metrocheck) SPEC_BASE=-; SPEC_ARGS=(--metrocheck) ;;
    audiocheck) SPEC_BASE=-; SPEC_ARGS=(--audiocheck) ;;
    keymapcheck) SPEC_BASE=-; SPEC_ARGS=(--keymapcheck) ;;
    scriptcheck) SPEC_ARGS=(--scriptcheck SCRATCH mus_abandoned_ship) ;;
    settingscheck) SPEC_BASE=-; SPEC_ARGS=(--settingscheck) ;;
    velmodelcheck) SPEC_BASE=-; SPEC_ARGS=(--velmodelcheck) ;;
    polycheck) SPEC_BASE=-; SPEC_ARGS=(--polycheck) ;;
    # samplecheck builds its own fake projects and requires a scratch dir
    # that does NOT exist yet.
    samplecheck)
        SPEC_BASE=-
        SPEC_ARGS=(--samplecheck SCRATCH ${PORYDAW_SAMPLE_CORPUS:+"$PORYDAW_SAMPLE_CORPUS"})
        ;;
    mkcheck) SPEC_BASE=forkbase; SPEC_ARGS=(--mkcheck SCRATCH mus_aqua_magma_hideout) ;;
    # The theme/font checks live in the separate porydaw_themechecks binary
    # (CTest's porydaw_theme_checks / porydaw_fontcheck /
    # porydaw_darkbase_check); same arguments and environment as CTest.
    themecheck) SPEC_KIND=theme; SPEC_BASE=-; SPEC_ARGS=(--themecheck) ;;
    fontcheck) SPEC_KIND=theme; SPEC_BASE=-; SPEC_ARGS=(--fontcheck) ;;
    darkbasecheck) SPEC_KIND=theme; SPEC_BASE=-; SPEC_ARGS=(--darkbasecheck) ;;
    *) return 1 ;;
    esac
    return 0
}

# ---- options --------------------------------------------------------------

usage() {
    cat <<'EOF'
usage: tools/run_checks.sh [options] <porydaw-binary> <decomp-checkout> [songsmk-fork]

Runs every porydaw harness against fresh scratch copies of a decomp project,
several at a time. Prints "ok: <name> — <last log line>" or a FAIL block per
harness, then "run_checks: PASS ..." or "run_checks: FAIL (N): names".
Exit status: 0 all passed, 1 a harness failed, 2 usage/setup error.

options:
  -j N, --jobs N           run N harnesses at once (env PORYDAW_CHECK_JOBS;
                           default min(cores, 8)). -j 1 runs them one by one.
  --only NAME[,NAME...]    run just these harnesses (repeatable); names as
                           printed in reports, see --list.
  --list                   print the harness names and exit.
  -h, --help               this text.

env:
  PORYDAW_CHECK_TIMEOUT    seconds per harness before it is killed and
                           reported as a failure (default 600).
  PORYDAW_CHECK_TMP        parent dir for scratch copies (default /dev/shm on
                           Linux when it has room, else $TMPDIR or /tmp).
  PORYDAW_SAMPLE_CORPUS    a BUILT decomp tree for samplecheck's corpus pass.
  ASAN_OPTIONS             defaults to detect_leaks=0 (the theme/font checks
                           keep the caller's value: they are leak-clean).

The theme/font checks (themecheck, fontcheck, darkbasecheck) run when
porydaw_themechecks sits beside <porydaw-binary>; mkcheck runs only with a
songs.mk-only fork as the third argument.
EOF
}

die() { # status message
    echo "run_checks: $2" >&2
    exit "$1"
}

all_names() {
    local n
    for n in $PARALLEL_NAMES $SERIAL_NAMES; do echo "$n"; done
}

JOBS="${PORYDAW_CHECK_JOBS:-}"
ONLY=""
POSITIONAL=()
while [ $# -gt 0 ]; do
    case "$1" in
    -h | --help)
        usage
        exit 0
        ;;
    --list)
        all_names
        exit 0
        ;;
    -j | --jobs)
        [ $# -ge 2 ] || die 2 "$1 needs a number"
        JOBS="$2"
        shift
        ;;
    -j*) JOBS="${1#-j}" ;;
    --jobs=*) JOBS="${1#--jobs=}" ;;
    --only)
        [ $# -ge 2 ] || die 2 "--only needs a comma-separated list of names"
        ONLY="$ONLY,$2"
        shift
        ;;
    --only=*) ONLY="$ONLY,${1#--only=}" ;;
    --)
        shift
        while [ $# -gt 0 ]; do
            POSITIONAL+=("$1")
            shift
        done
        break
        ;;
    -*)
        echo "run_checks: unknown option: $1" >&2
        usage >&2
        exit 2
        ;;
    *) POSITIONAL+=("$1") ;;
    esac
    shift
done

if [ ${#POSITIONAL[@]} -lt 2 ] || [ ${#POSITIONAL[@]} -gt 3 ]; then
    usage >&2
    exit 2
fi

cores() {
    local n
    n=$(nproc 2>/dev/null) || n=$(sysctl -n hw.ncpu 2>/dev/null) || n=4
    case "$n" in '' | *[!0-9]*) n=4 ;; esac
    echo "$n"
}
if [ -z "$JOBS" ]; then
    JOBS=$(cores)
    [ "$JOBS" -gt 8 ] && JOBS=8
fi
# Digits only, then base 10 (a leading 0 would otherwise read as octal: -j 08
# is a bash error and -j 00 is zero).
case "$JOBS" in '' | *[!0-9]*) die 2 "jobs must be a positive integer, got: $JOBS" ;; esac
JOBS=$((10#$JOBS))
[ "$JOBS" -gt 0 ] || die 2 "jobs must be a positive integer, got: 0"

TIMEOUT="${PORYDAW_CHECK_TIMEOUT:-600}"
case "$TIMEOUT" in '' | *[!0-9]*) die 2 "PORYDAW_CHECK_TIMEOUT must be a positive integer, got: $TIMEOUT" ;; esac
TIMEOUT=$((10#$TIMEOUT))
[ "$TIMEOUT" -gt 0 ] || die 2 "PORYDAW_CHECK_TIMEOUT must be a positive integer, got: 0"

# Selection: SELECTED is " name name ... " in launch order.
SELECTED=" "
if [ -n "$ONLY" ]; then
    IFS=, read -r -a only_list <<<"$ONLY"
    for want in ${only_list[@]+"${only_list[@]}"}; do
        [ -n "$want" ] || continue
        if ! spec "$want"; then
            echo "run_checks: unknown harness: $want" >&2
            echo "valid names: $(all_names | tr '\n' ' ')" >&2
            exit 2
        fi
    done
    for n in $PARALLEL_NAMES $SERIAL_NAMES; do
        case ",$ONLY," in *",$n,"*) SELECTED="$SELECTED$n " ;; esac
    done
    [ "$SELECTED" != " " ] || die 2 "--only selected nothing"
else
    for n in $PARALLEL_NAMES $SERIAL_NAMES; do SELECTED="$SELECTED$n "; done
fi
selected() { case "$SELECTED" in *" $1 "*) return 0 ;; esac; return 1; }

# ---- paths ----------------------------------------------------------------

IS_WINDOWS=0
case "$(uname -s)" in MINGW* | MSYS* | CYGWIN*) IS_WINDOWS=1 ;; esac

absdir() { (cd "$1" 2>/dev/null && pwd -P); }
absfile() { # resolves symlinks with readlink -f where it exists (GNU, macOS 12.3+)
    local r
    if r=$(readlink -f "$1" 2>/dev/null) && [ -n "$r" ]; then
        echo "$r"
        return
    fi
    local d
    d=$(absdir "$(dirname "$1")") || return 1
    echo "$d/$(basename "$1")"
}

BIN=$(absfile "${POSITIONAL[0]}") || BIN="${POSITIONAL[0]}"
SRC=$(absdir "${POSITIONAL[1]}") || SRC="${POSITIONAL[1]}"
FORK=""
if [ ${#POSITIONAL[@]} -ge 3 ]; then
    FORK=$(absdir "${POSITIONAL[2]}") || FORK="${POSITIONAL[2]}"
fi
[ -f "$BIN" ] && [ -x "$BIN" ] || die 2 "not executable: $BIN"
[ -f "$SRC/sound/song_table.inc" ] || die 2 "not a decomp project (no sound/song_table.inc): $SRC"
if [ -n "$FORK" ] && [ ! -f "$FORK/sound/song_table.inc" ]; then
    die 2 "fork is not a decomp project: $FORK"
fi
SCRIPT_DIR=$(absdir "$(dirname "$0")") || die 2 "cannot locate the script directory"

# The decomp build names host tools with .exe on Windows. Pass an explicit
# source-tree path so scratch copies work on either platform. The .exe probe
# only runs under a Windows shell: a POSIX host cannot execute a PE binary,
# so a stray .exe there must fall through to the not-found skip below rather
# than shadow (or masquerade as) a native build.
MID2AGB="$SRC/tools/mid2agb/mid2agb"
if [ "$IS_WINDOWS" = 1 ] && [ -f "$MID2AGB.exe" ]; then MID2AGB="$MID2AGB.exe"; fi
MID2AGB_ARGS=()
[ -f "$MID2AGB" ] && MID2AGB_ARGS=("$MID2AGB")

# porydaw_themechecks is built beside porydaw (BUILD_TESTING, the default).
# A macOS bundle binary (build/porydaw.app/Contents/MacOS/porydaw) has it
# beside the .app instead.
THEMEBIN=""
bindir=$(dirname "$BIN")
for d in "$bindir" "$bindir/../../.."; do
    if [ -f "$d/porydaw_themechecks" ] && [ -x "$d/porydaw_themechecks" ]; then
        THEMEBIN="$d/porydaw_themechecks"
        break
    fi
    if [ "$IS_WINDOWS" = 1 ] && [ -f "$d/porydaw_themechecks.exe" ]; then
        THEMEBIN="$d/porydaw_themechecks.exe"
        break
    fi
done

# The theme checks are leak-clean and ran under CTest with the caller's ASAN
# settings (leak detection on by default), so they get those back.
CALLER_ASAN_SET=0
CALLER_ASAN_OPTIONS=""
if [ -n "${ASAN_OPTIONS+set}" ]; then
    CALLER_ASAN_SET=1
    CALLER_ASAN_OPTIONS="$ASAN_OPTIONS"
fi
export QT_QPA_PLATFORM=offscreen
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}"

# ---- which harnesses actually run -----------------------------------------

RUN_PARALLEL=()
RUN_SERIAL=()
SKIPS=0
SKIPPED="" # " name name"
NEED_BASE=0
NEED_FORK=0
NBASE_JOBS=0
for n in $PARALLEL_NAMES $SERIAL_NAMES; do
    selected "$n" || continue
    spec "$n"
    case "$SPEC_KIND" in
    theme)
        if [ -z "$THEMEBIN" ]; then
            echo "skip: $n (no porydaw_themechecks beside $BIN; build with BUILD_TESTING=ON)"
            SKIPS=$((SKIPS + 1))
            SKIPPED="$SKIPPED $n"
            continue
        fi
        ;;
    py)
        if ! command -v python3 >/dev/null 2>&1; then
            echo "skip: $n (no python3)"
            SKIPS=$((SKIPS + 1))
            SKIPPED="$SKIPPED $n"
            continue
        fi
        ;;
    esac
    if [ "$SPEC_BASE" = forkbase ] && [ -z "$FORK" ]; then
        echo "skip: $n (pass a songs.mk-only fork checkout as the 3rd argument)"
        SKIPS=$((SKIPS + 1))
        SKIPPED="$SKIPPED $n"
        continue
    fi
    case "$SPEC_BASE" in
    base) NEED_BASE=1 NBASE_JOBS=$((NBASE_JOBS + 1)) ;;
    forkbase) NEED_FORK=1 NBASE_JOBS=$((NBASE_JOBS + 1)) ;;
    esac
    case " $SERIAL_NAMES " in
    *" $n "*) RUN_SERIAL+=("$n") ;;
    *) RUN_PARALLEL+=("$n") ;;
    esac
done
NRUN=$((${#RUN_PARALLEL[@]} + ${#RUN_SERIAL[@]}))
# Everything --only names was asked for explicitly: a skip there is an error,
# not a quiet PASS.
if [ -n "$ONLY" ] && [ "$SKIPS" -gt 0 ]; then
    die 2 "--only named harnesses that cannot run here (see skip: above):$SKIPPED"
fi
[ "$NRUN" -gt 0 ] || die 2 "no harness to run"

# ---- timeout tool ---------------------------------------------------------

# GNU timeout (gtimeout from Homebrew coreutils) runs the harness in its own
# process group and signals the whole group, so a harness's children die
# with it. -k: SIGKILL if SIGTERM didn't end it within 10 s.
TIMEOUT_CMD=""
if command -v timeout >/dev/null 2>&1; then
    TIMEOUT_CMD=timeout
elif command -v gtimeout >/dev/null 2>&1; then
    TIMEOUT_CMD=gtimeout
else
    echo "note: no timeout/gtimeout found; harnesses run without a time limit"
fi

# ---- scratch root ---------------------------------------------------------

ROOT_PREFIX="porydaw-checks."
ROOT_MARKER="porydaw-checks.pid"
DEFAULT_TMP="${TMPDIR:-/tmp}"
DEFAULT_TMP="${DEFAULT_TMP%/}"
[ -n "$DEFAULT_TMP" ] || DEFAULT_TMP=/tmp

# Remove scratch roots left by sweeps that died without cleaning up (kill -9,
# a closed terminal). Only directories we own that carry our pid-file marker
# naming a process that no longer exists are touched.
clean_stale_roots() {
    local parent d pid
    for parent in ${PORYDAW_CHECK_TMP:+"$PORYDAW_CHECK_TMP"} /dev/shm "$DEFAULT_TMP"; do
        [ -d "$parent" ] || continue
        for d in "$parent/$ROOT_PREFIX"*; do
            [ -d "$d" ] && [ -O "$d" ] && [ -f "$d/$ROOT_MARKER" ] || continue
            pid=$(head -1 "$d/$ROOT_MARKER" 2>/dev/null)
            case "$pid" in '' | *[!0-9]*) continue ;; esac
            [ "$pid" = "$$" ] && continue
            kill -0 "$pid" 2>/dev/null && continue
            echo "run_checks: removing stale scratch root $d (pid $pid is gone)"
            rm -rf "$d"
        done
    done
}
clean_stale_roots

skip_entry() { # top-level entries not copied: VCS metadata and ROM build output
    case "$1" in .git | build | *.elf | *.gba | *.map | *.sav) return 0 ;; esac
    return 1
}

tree_kb() { # src: KiB that a base copy of src takes (empty on failure)
    local e out
    local entries=()
    for e in "$1"/* "$1"/.[!.]*; do
        [ -e "$e" ] || continue
        skip_entry "$(basename "$e")" && continue
        entries+=("$e")
    done
    [ ${#entries[@]} -gt 0 ] || {
        echo 0
        return
    }
    out=$(du -sk "${entries[@]}" 2>/dev/null) || return 1
    echo "$out" | awk '{ s += $1 } END { print s + 0 }'
}

free_kb() { # dir
    df -Pk "$1" 2>/dev/null | awk 'NR == 2 { print $4 }'
}

# KiB of the largest base copy this run makes (0 with none); empty when du
# can't tell.
TREE_KB=""
tree_size() {
    local size=0 s
    if [ "$NEED_BASE" = 1 ]; then
        s=$(tree_kb "$SRC") || return 1
        case "$s" in '' | *[!0-9]*) return 1 ;; esac
        size=$s
    fi
    if [ "$NEED_FORK" = 1 ]; then
        s=$(tree_kb "$FORK") || return 1
        case "$s" in '' | *[!0-9]*) return 1 ;; esac
        [ "$s" -gt "$size" ] && size=$s
    fi
    TREE_KB=$size
}

room_for() { # dir copies: free space for that many tree copies, with a 25 %
    # margin and 256 MiB to spare
    [ -n "$TREE_KB" ] || tree_size || return 1
    local avail
    avail=$(free_kb "$1")
    case "$avail" in '' | *[!0-9]*) return 1 ;; esac
    [ "$avail" -ge $(($2 * TREE_KB * 5 / 4 + 262144)) ]
}

is_ram_fs() { # dir: tmpfs/ramfs (Linux; elsewhere we can't tell cheaply)
    case "$(stat -f -c %T "$1" 2>/dev/null)" in tmpfs | ramfs) return 0 ;; esac
    return 1
}

# Copies alive at once: the bases plus one per concurrent base-using harness.
PEAK_COPIES=$NBASE_JOBS
[ "$PEAK_COPIES" -gt "$JOBS" ] && PEAK_COPIES=$JOBS
PEAK_COPIES=$((PEAK_COPIES + NEED_BASE + NEED_FORK))

# /dev/shm only on Linux (MSYS/Cygwin emulate it on disk) and only when it
# has room. Any doubt -> the normal temp dir.
shm_fits() {
    [ "$(uname -s)" = Linux ] || return 1
    [ -d /dev/shm ] && [ -w /dev/shm ] || return 1
    room_for /dev/shm "$PEAK_COPIES"
}

if [ -n "${PORYDAW_CHECK_TMP:-}" ]; then
    [ -d "$PORYDAW_CHECK_TMP" ] && [ -w "$PORYDAW_CHECK_TMP" ] ||
        die 2 "PORYDAW_CHECK_TMP is not a writable directory: $PORYDAW_CHECK_TMP"
    TMPPARENT="${PORYDAW_CHECK_TMP%/}"
    [ -n "$TMPPARENT" ] || TMPPARENT=/
    WHERE="PORYDAW_CHECK_TMP"
elif shm_fits; then
    TMPPARENT=/dev/shm
    WHERE="RAM-backed"
else
    TMPPARENT="$DEFAULT_TMP"
    WHERE="disk temp dir"
fi

# On a disk, deleting a finished harness's tree while others run stalls the
# filesystem for everyone (measured on WSL2 ext4: draftcheck 8 s -> 49 s,
# cpuprofilecheck and scriptcheck failing their timing checks). There the
# finished trees move to trash/ and go at the very end, when the disk has
# room to keep them all. On a RAM filesystem they go at once to free memory.
DEFER_RM=0
if [ "$TMPPARENT" != /dev/shm ] && ! is_ram_fs "$TMPPARENT" &&
    room_for "$TMPPARENT" $((NBASE_JOBS + NEED_BASE + NEED_FORK)); then
    DEFER_RM=1
fi

ROOT=$(mktemp -d "$TMPPARENT/${ROOT_PREFIX}XXXXXX") || die 2 "cannot create a scratch root in $TMPPARENT"
echo "$$" >"$ROOT/$ROOT_MARKER"
mkdir -p "$ROOT/logs" "$ROOT/status" "$ROOT/pids" "$ROOT/trash"
echo "run_checks: scratch $ROOT ($WHERE), $JOBS jobs, ${TIMEOUT} s timeout per harness"

# ---- cleanup --------------------------------------------------------------

LIVE_PIDS=() # job runners and base copiers still running (our children)
LIVE_NAMES=()
BASE_PID=""
FORK_PID=""

kill_harnesses() { # signal: every harness a runner recorded and hasn't reaped
    local f pid
    for f in "$ROOT/pids"/*; do
        [ -f "$f" ] || continue
        pid=$(cat "$f" 2>/dev/null)
        case "$pid" in '' | *[!0-9]*) continue ;; esac
        # With timeout the harness leads its own process group.
        [ -n "$TIMEOUT_CMD" ] && kill "-$1" -- "-$pid" 2>/dev/null
        kill "-$1" "$pid" 2>/dev/null
    done
}

harnesses_alive() {
    local f pid
    for f in "$ROOT/pids"/*; do
        [ -f "$f" ] || continue
        pid=$(cat "$f" 2>/dev/null)
        case "$pid" in '' | *[!0-9]*) continue ;; esac
        kill -0 "$pid" 2>/dev/null && return 0
    done
    return 1
}

CLEANED=0
cleanup() {
    [ "$CLEANED" = 1 ] && return
    CLEANED=1
    [ -n "${ROOT:-}" ] && [ -f "$ROOT/$ROOT_MARKER" ] || return
    local p i
    kill_harnesses TERM
    for p in ${LIVE_PIDS[@]+"${LIVE_PIDS[@]}"} $BASE_PID $FORK_PID; do
        kill -TERM "$p" 2>/dev/null
    done
    # Up to 5 s for the harnesses to go, then SIGKILL.
    i=0
    while harnesses_alive && [ $i -lt 50 ]; do
        sleep 0.1
        i=$((i + 1))
    done
    harnesses_alive && kill_harnesses KILL
    for p in ${LIVE_PIDS[@]+"${LIVE_PIDS[@]}"} $BASE_PID $FORK_PID; do
        wait "$p" 2>/dev/null
    done
    rm -rf "$ROOT"
}
on_signal() {
    trap '' INT TERM HUP
    echo
    echo "run_checks: interrupted ($1), stopping harnesses and cleaning up" >&2
    cleanup
    case "$1" in INT) exit 130 ;; HUP) exit 129 ;; *) exit 143 ;; esac
}
trap cleanup EXIT
trap 'on_signal INT' INT
trap 'on_signal TERM' TERM
trap 'on_signal HUP' HUP

# ---- base copies ----------------------------------------------------------

copy_tree() { # src dst (in a background subshell): the tree minus skip_entry
    trap - EXIT INT HUP
    local cp_pid=""
    trap '[ -n "$cp_pid" ] && kill "$cp_pid" 2>/dev/null; exit 143' TERM
    mkdir -p "$2" || exit 1
    local entry
    for entry in "$1"/* "$1"/.[!.]*; do
        [ -e "$entry" ] || continue
        skip_entry "$(basename "$entry")" && continue
        cp -R "$entry" "$2/" &
        cp_pid=$!
        wait "$cp_pid" || exit 1
    done
    exit 0
}

BASE_READY=1
FORK_READY=1
if [ "$NEED_BASE" = 1 ]; then
    BASE_READY=0
    copy_tree "$SRC" "$ROOT/base" &
    BASE_PID=$!
fi
if [ "$NEED_FORK" = 1 ]; then
    FORK_READY=0
    copy_tree "$FORK" "$ROOT/forkbase" &
    FORK_PID=$!
fi

poll_bases() { # marks finished copies ready; a failed copy aborts the sweep
    local rc
    if [ "$BASE_READY" = 0 ] && ! kill -0 "$BASE_PID" 2>/dev/null; then
        wait "$BASE_PID"
        rc=$?
        BASE_PID=""
        [ $rc -eq 0 ] || die 2 "copying $SRC into the scratch root failed"
        BASE_READY=1
    fi
    if [ "$FORK_READY" = 0 ] && ! kill -0 "$FORK_PID" 2>/dev/null; then
        wait "$FORK_PID"
        rc=$?
        FORK_PID=""
        [ $rc -eq 0 ] || die 2 "copying $FORK into the scratch root failed"
        FORK_READY=1
    fi
}

base_ready() {
    case "$1" in
    base) [ "$BASE_READY" = 1 ] ;;
    forkbase) [ "$FORK_READY" = 1 ] ;;
    *) return 0 ;;
    esac
}

# ---- one harness (runs in a background subshell) --------------------------

# Writes "<exit status> <wall ms>" to status/NAME when done; the harness pid
# goes to pids/NAME while it runs so cleanup can kill it.
run_job() {
    local name="$1"
    trap - EXIT INT HUP
    local hpid=""
    # jobs -p also covers the window between the harness's & and hpid=$!.
    trap '[ -n "$hpid" ] && { [ -n "$TIMEOUT_CMD" ] && kill -TERM -- "-$hpid" 2>/dev/null; kill -TERM "$hpid" 2>/dev/null; }; kill -TERM $(jobs -p) 2>/dev/null; exit 143' TERM
    spec "$name"
    local scratch="$ROOT/s-$name" log="$ROOT/logs/$name.log"
    local status_file="$ROOT/status/$name"
    if [ "$SPEC_BASE" != - ]; then
        if ! cp -R "$ROOT/$SPEC_BASE" "$scratch" 2>"$log"; then
            echo "run_checks: could not copy the scratch tree" >>"$log"
            echo "1 0" >"$status_file.tmp" && mv "$status_file.tmp" "$status_file"
            exit 0
        fi
    fi
    local args=() a cmd=()
    for a in ${SPEC_ARGS[@]+"${SPEC_ARGS[@]}"}; do
        [ "$a" = SCRATCH ] && a="$scratch"
        args+=("$a")
    done
    case "$SPEC_KIND" in
    bin) cmd=("$BIN") ;;
    theme)
        cmd=("$THEMEBIN")
        # As in CTest: fontcheck runs on the native platform on Windows so it
        # exercises the real font stack; everything else stays offscreen.
        [ "$name" = fontcheck ] && [ "$IS_WINDOWS" = 1 ] && unset QT_QPA_PLATFORM
        if [ "$CALLER_ASAN_SET" = 1 ]; then
            export ASAN_OPTIONS="$CALLER_ASAN_OPTIONS"
        else
            unset ASAN_OPTIONS
        fi
        ;;
    py) cmd=(python3 "$SCRIPT_DIR/gen_scripting_docs.py") ;;
    esac
    [ -n "$TIMEOUT_CMD" ] && cmd=("$TIMEOUT_CMD" -k 10 "$TIMEOUT" "${cmd[@]}")
    local t0 t1 rc
    t0=$(now_ms)
    "${cmd[@]}" ${args[@]+"${args[@]}"} </dev/null >"$log" 2>&1 &
    hpid=$!
    echo "$hpid" >"$ROOT/pids/$name"
    wait "$hpid" 2>/dev/null # keeps the status, drops bash's "Segmentation fault" line
    rc=$?
    t1=$(now_ms)
    rm -f "$ROOT/pids/$name"
    hpid=""
    if [ "$DEFER_RM" = 1 ]; then
        [ -e "$scratch" ] && mv "$scratch" "$ROOT/trash/$name"
    else
        rm -rf "$scratch"
    fi
    echo "$rc $((t1 - t0))" >"$status_file.tmp" && mv "$status_file.tmp" "$status_file"
    exit 0
}

# ---- reporting ------------------------------------------------------------

FAILS=()
report() { # name: prints the harness's block from its status file and log
    local name="$1" log="$ROOT/logs/$1.log" rc ms
    rc=""
    ms=0
    if [ -f "$ROOT/status/$name" ]; then
        read -r rc ms <"$ROOT/status/$name"
    fi
    [ -f "$log" ] || : >"$log"
    case "$rc" in '' | *[!0-9]*) rc=255 ;; esac
    case "$ms" in '' | *[!0-9]*) ms=0 ;; esac
    if [ "$rc" -eq 0 ]; then
        echo "ok: $name — $(tail -1 "$log")  [$(fmt_s "$ms") s]"
        return
    fi
    FAILS+=("$name")
    if [ -n "$TIMEOUT_CMD" ] && { [ "$rc" -eq 124 ] || { [ "$rc" -eq 137 ] && [ "$ms" -ge $((TIMEOUT * 1000)) ]; }; }; then
        echo "FAIL: $name (timed out after $TIMEOUT s)"
    elif [ ! -f "$ROOT/status/$name" ]; then
        echo "FAIL: $name (the harness runner died) [$(fmt_s "$ms") s]"
    else
        echo "FAIL: $name (exit $rc) [$(fmt_s "$ms") s]"
    fi
    # Harness assertions print "<name>: FAIL: <what>" wherever they fire;
    # surface those first so a chatty log's tail can't hide them.
    grep -n "FAIL:" "$log" | head -20
    echo "--- last 40 lines ---"
    tail -40 "$log"
}

# ---- scheduler ------------------------------------------------------------

# run_phase LIMIT NAME...: runs the named harnesses, at most LIMIT at once,
# in order (a harness whose base copy isn't finished yet waits while later
# base-less ones start). Each block prints when its harness finishes.
run_phase() {
    local limit="$1"
    shift
    local pending=("$@") next i n pid keep_pids keep_names done_one
    while [ ${#pending[@]} -gt 0 ] || [ ${#LIVE_NAMES[@]} -gt 0 ]; do
        poll_bases
        # Launch while there is room.
        while [ ${#LIVE_NAMES[@]} -lt "$limit" ] && [ ${#pending[@]} -gt 0 ]; do
            next=""
            for i in "${!pending[@]}"; do
                spec "${pending[$i]}"
                if base_ready "$SPEC_BASE"; then
                    next="${pending[$i]}"
                    unset 'pending[i]'
                    break
                fi
            done
            [ -n "$next" ] || break
            pending=(${pending[@]+"${pending[@]}"})
            run_job "$next" &
            LIVE_PIDS+=("$!")
            LIVE_NAMES+=("$next")
        done
        # Reap the finished ones.
        keep_pids=()
        keep_names=()
        done_one=0
        i=0
        while [ $i -lt ${#LIVE_NAMES[@]} ]; do
            n="${LIVE_NAMES[$i]}"
            pid="${LIVE_PIDS[$i]}"
            if [ -f "$ROOT/status/$n" ] || ! kill -0 "$pid" 2>/dev/null; then
                wait "$pid" 2>/dev/null
                rm -f "$ROOT/pids/$n"
                report "$n"
                done_one=1
            else
                keep_pids+=("$pid")
                keep_names+=("$n")
            fi
            i=$((i + 1))
        done
        LIVE_PIDS=(${keep_pids[@]+"${keep_pids[@]}"})
        LIVE_NAMES=(${keep_names[@]+"${keep_names[@]}"})
        [ "$done_one" = 1 ] || sleep 0.1
    done
}

run_phase "$JOBS" ${RUN_PARALLEL[@]+"${RUN_PARALLEL[@]}"}
run_phase 1 ${RUN_SERIAL[@]+"${RUN_SERIAL[@]}"}
# Nothing selected needed them, or they finished: make sure no copier lingers.
while [ "$BASE_READY" = 0 ] || [ "$FORK_READY" = 0 ]; do
    poll_bases
    sleep 0.1
done

SWEEP_MS=$(($(now_ms) - SWEEP_T0))
echo
plural=es
[ "$NRUN" -eq 1 ] && plural=""
echo "run_checks: $NRUN harness$plural in $(fmt_s "$SWEEP_MS") s wall (jobs=$JOBS, $WHERE scratch)"
if [ ${#FAILS[@]} -ne 0 ]; then
    echo "run_checks: FAIL (${#FAILS[@]}): ${FAILS[*]}"
    exit 1
fi
if [ -n "$ONLY" ]; then
    echo "run_checks: PASS ($NRUN selected harness$plural)"
elif [ "$SKIPS" -gt 0 ]; then
    skipped=${SKIPPED# }
    skipped=${skipped// /, }
    echo "run_checks: PASS (all harnesses; skipped: $skipped)"
else
    echo "run_checks: PASS (all harnesses)"
fi
