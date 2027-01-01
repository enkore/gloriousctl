#!/bin/sh
# Regression tests for gloriousctl, run by `make check`.
#
# The binary under test is linked against tests/mock/mock_hidapi.c, an
# in-memory mouse. Nothing here talks to real hardware.
#
# Usage: tests/run-tests.sh ./tests/gloriousctl-mock

BIN=${1:?usage: run-tests.sh PATH-TO-MOCK-BINARY}
unset MOCK_PIDS MOCK_FW MOCK_CFG MOCK_FAIL

TESTS=0
FAILED=0
OUT=
CUR=

fail() {
    FAILED=$((FAILED + 1))
    printf 'FAIL: %s\n      %s\n' "$CUR" "$1"
}

# run EXPECTED-EXIT [VAR=value ...] BINARY [ARGS ...]
run() {
    want=$1
    shift
    TESTS=$((TESTS + 1))
    CUR=$(printf '%s ' "$@" | sed "s|$BIN|gloriousctl|")
    OUT=$(env "$@" 2>&1)
    got=$?
    [ "$got" -eq "$want" ] || fail "exit status $got, expected $want"
}

# The output of the last run contains / does not contain the text.
has() {
    case "$OUT" in
    *"$1"*) ;;
    *) fail "missing: $1" ;;
    esac
}
hasnt() {
    case "$OUT" in
    *"$1"*) fail "unexpected: $1" ;;
    esac
}

# The configuration write of the last run changed exactly these bytes.
wrote() {
    printf '%s\n' "$OUT" | grep -qxF "MOCK CFGSET id=04 cmd=11 wlen=${2:-123} len=520 diff: $1" ||
        fail "expected write of: $1"
}
# Nothing at all was sent to or read from the mouse.
untouched() { hasnt "MOCK"; }
# The mouse was read, but its configuration was not written.
no_write() { hasnt "MOCK CFGSET"; }

# --- command line without a device -----------------------------------------

run 2 "$BIN";                       has "Usage:"; untouched
run 0 "$BIN" --help;                has "Known mice"; has "--select-dpi"; untouched
run 0 "$BIN" --version;             has "gloriousctl 0."; untouched
run 2 "$BIN" --bogus;               untouched
run 2 "$BIN" stray;                 has "Unexpected argument"; untouched
run 2 "$BIN" --info stray;          untouched
run 2 "$BIN" --info --listen;       has "cannot be combined"; untouched
run 2 "$BIN" --info --set-dpi 400;  has "cannot be combined"; untouched
run 2 "$BIN" --dry-run --info;      untouched
run 2 "$BIN" --verbose;             has "Nothing to do"; untouched

# --- invalid values are rejected before any HID traffic --------------------

run 2 "$BIN" --set-dpi "";                    has "empty value"; untouched
run 2 "$BIN" --set-dpi 400,,800;              untouched
run 2 "$BIN" --set-dpi 400,;                  untouched
run 2 "$BIN" --set-dpi 150;                   has "multiple of 100"; untouched
run 2 "$BIN" --set-dpi 0;                     untouched
run 2 "$BIN" --set-dpi 25700;                 untouched
run 2 "$BIN" --set-dpi -400;                  untouched
run 2 "$BIN" --set-dpi 400,800rest,1600;      has "not a number"; untouched
run 2 "$BIN" --set-dpi 100,200,300,400,500,600,700; has "at most 6"; untouched
run 2 "$BIN" --set-dpi 400 --set-dpi 800;     has "more than once"; untouched
run 2 "$BIN" --set-dpi-color 1234567;         has "expected RRGGBB"; untouched
run 2 "$BIN" --set-dpi-color 12345g;          untouched
run 2 "$BIN" --set-dpi-color ff0000,;         untouched
run 2 "$BIN" --select-dpi 0;                  untouched
run 2 "$BIN" --select-dpi 9;                  untouched
run 2 "$BIN" --set-effect nonsense;           has "unknown effect"; untouched
run 2 "$BIN" --set-colors ff0000,00ff00,0000ff,ff0000,00ff00,0000ff,ff0000,00ff00; untouched
run 2 "$BIN" --set-brightness 5;              untouched
run 2 "$BIN" --set-speed 0;                   untouched
run 2 "$BIN" --set-speed 4;                   untouched
run 2 "$BIN" --set-debounce-time 3;           untouched
run 2 "$BIN" --set-debounce-time 5;           has "even number"; untouched
run 2 "$BIN" --set-debounce-time 18;          untouched
run 2 "$BIN" --set-debounce-time 16ms;        untouched
run 2 "$BIN" --set-polling-rate 300;          has "125, 250, 500, 1000"; untouched
run 2 "$BIN" --set-dpi;                       untouched

# --- device discovery and selection ----------------------------------------

run 1 MOCK_PIDS=none "$BIN" --info;           has "No supported device found"; has "MOCK EXIT"
run 1 MOCK_PIDS=none "$BIN" --list-devices
run 0 "$BIN" --list-devices
has "/dev/mock0-if1"; has "258a:0036"; has "Glorious Model O/O-"; hasnt "if0"; hasnt "MOCK OPEN"
TESTS=$((TESTS + 1)); CUR="--list-devices lists a path once"
[ "$(printf '%s\n' "$OUT" | grep -c '^/dev/mock')" -eq 1 ] || fail "duplicate paths listed"

run 1 MOCK_PIDS=0036,0033 "$BIN" --info;      has "More than one"; has "/dev/mock1-if1"; hasnt "MOCK OPEN"
run 1 MOCK_PIDS=0036,0033 "$BIN" --set-dpi 800; hasnt "MOCK OPEN"
run 0 MOCK_PIDS=0036,0033 MOCK_FW=V102 "$BIN" --device /dev/mock1-if1 --info
has "Glorious Model D (258a:0033)"; has "MOCK OPEN /dev/mock1-if1"
run 1 "$BIN" --device /dev/mock0-if0 --info;  has "not the configuration interface"; hasnt "MOCK OPEN"
run 1 MOCK_FAIL=open "$BIN" --info;           has "Failed to open HID device"; has "MOCK EXIT"

# --- reading ----------------------------------------------------------------

run 0 "$BIN" --info
has "Device:             Glorious Model O/O- (258a:0036)"
has "Firmware version:   V103"
has "Sensor:             PMW3360 (up to 12000 DPI)"
has "Polling rate:       1000 Hz"
has "Lift-off distance:  2 mm"
has "Debounce time:      10 ms"
has "[x] DPI setting 1: 400 DPI"
has "[*] DPI setting 3: 1600 DPI"
has "[ ] DPI setting 5: 100 DPI"
has "#FFFF00"
has "RGB effect:         Off"
has "MOCK CLOSE"; has "MOCK EXIT"
hasnt "MOCK CMD 1d"   # no battery query on a wired mouse
hasnt "[38;2"         # no ANSI colors when the output is not a terminal
no_write

run 0 "$BIN" --verbose --info;                has "Configuration block, 131 bytes"; has "0080  00 01 00"
run 0 "$BIN" --inf;                           has "Firmware version"
run 0 MOCK_CFG=xy "$BIN" --info;              has "XY DPI independent: yes"; has "400/800 DPI"; has "1600/3200 DPI"
run 0 MOCK_CFG=pmw3389 "$BIN" --info;         has "PMW3389 (up to 16000 DPI)"; has "DPI setting 1: 300 DPI"
run 0 MOCK_CFG=badsensor "$BIN" --info;       has "Sensor:             unknown (0x77)"
run 0 MOCK_CFG=noled "$BIN" --info;           has "not supported by this mouse"
run 0 MOCK_CFG=rave "$BIN" --info
has "RGB effect:         Two-color rave"; has "Brightness:       4"; has "Speed:            2"
has "Colors:           #0000FF #FA6A03"
run 0 MOCK_CFG=breathing7 "$BIN" --info;      has "Seven-color breathing"; has "Colors:           #FF0000 #0000FF"
run 0 MOCK_CFG=unknownfx "$BIN" --info;       has "RGB effect:         unknown (0x06)"
run 0 MOCK_CFG=len123 "$BIN" --info;          hasnt "Lift-off"; hasnt "MOCK CMD 1a"; hasnt "Debounce"
run 0 MOCK_FW=V999 "$BIN" --info;             has "unknown model"; has "writing requires --force"

run 1 MOCK_FAIL=fwlen "$BIN" --info;          has "unexpected reply length 5"; has "MOCK CLOSE"
run 1 MOCK_FAIL=cfgget "$BIN" --info;         has "read configuration"
run 1 MOCK_CFG=short "$BIN" --info;           has "Unexpected configuration length 16"
run 1 MOCK_CFG=short "$BIN" --set-dpi 400;    no_write
run 1 MOCK_CFG=badheader "$BIN" --set-dpi 400; has "Unexpected configuration header"; no_write

# --- DPI --------------------------------------------------------------------

run 0 "$BIN" --set-dpi 800;                   wrote "11:34>11 12:f0>fe 13:03>07"
run 0 "$BIN" --set-dpi 400,800,1600,3200;     has "nothing written"; no_write
run 0 "$BIN" --set-dpi 400,800 --select-dpi 2; wrote "11:34>22 12:f0>fc"
run 0 "$BIN" --set-dpi 12000;                 wrote "11:34>11 12:f0>fe 13:03>77"
run 2 "$BIN" --set-dpi 12100;                 has "exceeds the 12000 DPI limit"; no_write
run 0 MOCK_CFG=pmw3389 "$BIN" --set-dpi 16000; wrote "11:34>11 12:f0>fe 13:03>a0"
run 2 MOCK_CFG=badsensor "$BIN" --set-dpi 400; has "unknown sensor type"; no_write
run 0 MOCK_CFG=xy "$BIN" --set-dpi 400,800
has "independent X/Y DPI is switched off"; wrote "10:84>04 15:0f>00 16:1f>00"

run 0 "$BIN" --select-dpi 1;                  wrote "11:34>14"
run 0 "$BIN" --select-dpi 3;                  has "nothing written"; no_write
run 2 "$BIN" --select-dpi 5;                  has "is not enabled"; no_write
run 2 "$BIN" --set-dpi 400,800 --select-dpi 3; no_write

run 0 "$BIN" --set-dpi-color 123456;          wrote "29:ff>12 30:ff>34 31:00>56"
run 0 "$BIN" --set-dpi-color ffff00,0000ff;   no_write

# --- polling rate -----------------------------------------------------------

run 0 "$BIN" --set-polling-rate 500;          wrote "10:04>03"
run 0 "$BIN" --set-polling-rate 125;          wrote "10:04>01"
run 0 "$BIN" --set-polling-rate 1000;         no_write
run 0 MOCK_CFG=xy "$BIN" --set-polling-rate 250; wrote "10:84>82"

# --- RGB effects ------------------------------------------------------------

run 0 "$BIN" --set-effect off;                no_write
run 0 "$BIN" --set-effect single;             wrote "53:00>02"
run 0 "$BIN" --set-effect single --set-colors 112233 --set-brightness 2
wrote "53:00>02 56:40>20 57:ff>11 58:00>33 59:00>22"
run 0 "$BIN" --set-effect glorious --set-speed 3; wrote "53:00>01 54:01>03"
run 0 "$BIN" --set-effect breathing7;         wrote "53:00>03"
run 0 "$BIN" --set-effect breathing7 --set-colors ff0000,00ff00; wrote "53:00>03 61:07>02 66:ff>00 67:00>ff"
run 0 "$BIN" --set-effect tail;               wrote "53:00>04"
run 0 "$BIN" --set-effect breathing --set-speed 3; wrote "53:00>05 84:02>03"
run 0 "$BIN" --set-effect rave --set-colors ff0000,00ff00 --set-brightness 2 --set-speed 1
wrote "53:00>07 116:42>21 117:00>ff 118:ff>00 120:fa>00 121:03>00 122:6a>ff"
run 0 "$BIN" --set-effect wave --set-brightness 1 --set-speed 3; wrote "53:00>09 124:42>13"
run 0 "$BIN" --set-effect breathing1 --set-colors 00ff00; wrote "53:00>0a 126:ff>00 128:00>ff"

run 2 "$BIN" --set-effect rave --set-colors ff0000;      has "exactly 2 color"; no_write
run 2 "$BIN" --set-effect breathing --set-colors ff0000; has "no color setting"; no_write
run 2 "$BIN" --set-effect glorious --set-brightness 2;   has "no brightness setting"; no_write
run 2 "$BIN" --set-effect single --set-speed 2;          has "no speed setting"; no_write
run 2 "$BIN" --set-brightness 2;                         has "effect 'off' has no brightness"; no_write
run 2 MOCK_CFG=noled "$BIN" --set-effect single;         has "no configurable lighting"; no_write
run 2 MOCK_CFG=len123 "$BIN" --set-effect wave;          has "not available on this mouse"; no_write
run 0 MOCK_CFG=len123 "$BIN" --set-effect rave;          wrote "53:00>07" 115

# Without --set-effect the parameters apply to the effect that is active.
run 0 MOCK_CFG=rave "$BIN" --set-brightness 1;           wrote "116:42>12"
run 0 MOCK_CFG=rave "$BIN" --set-colors 00ff00,ff0000
wrote "118:ff>00 119:00>ff 120:fa>ff 121:03>00 122:6a>00"
run 2 MOCK_CFG=unknownfx "$BIN" --set-speed 2;           has "use --set-effect"; no_write
run 2 "$BIN" --set-colors ff0000;                        has "effect 'off' has no color"; no_write

# The DM5 stores effect colors as RGB, the Glorious mice as RBG.
run 0 MOCK_PIDS=0027 MOCK_FW=3106 "$BIN" --set-effect single --set-colors 112233
wrote "53:00>02 57:ff>11 58:00>22 59:00>33"

# --- firmware gate ----------------------------------------------------------

run 1 MOCK_FW=V999 "$BIN" --set-dpi 800;           has "refusing to write"; no_write
run 0 MOCK_FW=V999 "$BIN" --force --set-dpi 800;   wrote "11:34>11 12:f0>fe 13:03>07"
run 0 MOCK_FW=V999 "$BIN" --dry-run --set-dpi 800; no_write
run 1 MOCK_PIDS=0027 MOCK_FW=V161 "$BIN" --info;   has "G-Wolves Hati"; has "not supported"; hasnt "MOCK CMD 11"
run 1 MOCK_PIDS=0027 MOCK_FW=V161 "$BIN" --force --set-dpi 800; no_write

# --- dry run ----------------------------------------------------------------

run 0 "$BIN" --dry-run --set-dpi 800
has "offset  11: 34 -> 11"; has "3 configuration byte(s) would change"; no_write
run 0 "$BIN" --dry-run --set-debounce-time 8
has "debounce time 10 ms -> 8 ms"; hasnt "MOCK CMD 1a 04"; no_write

# --- debounce ---------------------------------------------------------------

run 0 "$BIN" --set-debounce-time 8
has "MOCK CMD 1a 04"; has "from 10 ms to 8 ms"; no_write
run 0 "$BIN" --set-debounce-time 10;               has "already 10 ms"; hasnt "MOCK CMD 1a 05"; no_write
run 0 "$BIN" --set-dpi 800 --set-debounce-time 16
wrote "11:34>11 12:f0>fe 13:03>07"; has "MOCK CMD 1a 08"
run 1 MOCK_FAIL=debounceget "$BIN" --set-dpi 800 --set-debounce-time 8
hasnt "MOCK CMD 1a 04"; no_write
run 1 MOCK_FAIL=debounceset "$BIN" --set-dpi 800 --set-debounce-time 8
has "only the debounce time failed"
run 2 MOCK_CFG=len123 "$BIN" --set-debounce-time 8; has "not supported by this mouse"; hasnt "MOCK CMD 1a"

# --- write failures ---------------------------------------------------------

run 1 MOCK_FAIL=cfgset "$BIN" --set-dpi 800;       has "write configuration"; hasnt "Configuration written"
run 1 MOCK_FAIL=shortwrite "$BIN" --set-dpi 800;   has "only 131 of 520 bytes"; hasnt "Configuration written"

# --- listen -----------------------------------------------------------------

# The mock sends a key press, a media key and one DPI change, then unplugs.
run 1 "$BIN" --listen
has "Active DPI setting: 2, X DPI: 800, Y DPI: 800"; has "read input report"; no_write
TESTS=$((TESTS + 1)); CUR="--listen ignores keyboard reports"
[ "$(printf '%s\n' "$OUT" | grep -c 'Active DPI setting')" -eq 1 ] || fail "non-DPI report shown"
run 1 "$BIN" --verbose --listen;                   has "Ignoring input report 0x01 (8 bytes)"

# ---------------------------------------------------------------------------

if [ "$FAILED" -ne 0 ]; then
    printf '%d of %d tests FAILED\n' "$FAILED" "$TESTS"
    exit 1
fi
printf 'All %d tests passed\n' "$TESTS"
