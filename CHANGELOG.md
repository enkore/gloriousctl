# Changelog

All notable changes to this project are documented in this file. The format
follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [0.2.0] - unreleased

A rework for safety and correctness, based on a technical audit of the code.
Everything below is covered by `make check` against a simulated mouse. On a
wired Model O (`258a:0036`, V103) reading and `--select-dpi` were verified on
hardware; the other setters were not yet re-tested on a real mouse.

### Added

- `--select-dpi N` makes a DPI setting the active one.
- `--set-polling-rate 125|250|500|1000`.
- `--info` shows the sensor, polling rate, lift-off distance, debounce time
  and the brightness, speed and colors of the active RGB effect.
- `--dry-run` prints the configuration bytes that would change without
  writing anything.
- `--list-devices` and `--device PATH` to choose between several mice.
- `--verbose` for diagnostics and the hex dump of the configuration.
- `--version`.
- `--force` to write to a mouse whose firmware version is not known.
- Sensor dependent DPI limits and encoding (PMW3360, PMW3389, PMW3327,
  PAW3325, PMW3212).
- Configuration blocks of 123 to 167 bytes are accepted; the write length
  follows the length that was read.
- `make check` with a mock HID layer, `make install`, `make install-udev`,
  `make uninstall`, and a CI workflow for GCC and Clang.
- `udev/69-gloriousctl.rules`, limited to the configuration interface and the
  logged-in user.
- This changelog.

### Changed

- Every argument is validated before any HID traffic. Lists with empty or
  partly numeric values, colors that are not six hex digits, DPI values that
  are not a multiple of 100 or exceed the sensor limit, odd debounce times,
  unknown effect names, repeated options and stray arguments are errors.
- The configuration is only written after its length, report ID and command
  echo were checked, and only when a byte actually changes.
- `--set-debounce-time` no longer rewrites the whole configuration.
- Writing requires a known firmware version for the USB ID (see `--force`).
- With more than one supported mouse connected a device must be chosen
  explicitly. The G-Wolves Hati, which shares `258a:0027` with the DM5 but
  uses another report format, is recognised and refused.
- `--set-colors`, `--set-brightness` and `--set-speed` apply to the active
  effect when `--set-effect` is not given. Values that are not given keep
  their current setting; previously brightness and speed were reset to 4 and
  3, and a missing color became black.
- An option an effect does not have is rejected instead of silently ignored.
- `--set-speed` accepts 1-3 (was 0-3).
- `--set-dpi` keeps the active setting valid when the number of settings
  shrinks, and switches a mouse with independent X/Y DPI back to one value
  per setting instead of writing into the wrong layout.
- `--listen` only reports input report 7 and ignores the keyboard and media
  key reports on the same interface.
- The hex dump and other debug output moved behind `--verbose`. ANSI colors
  are only used on a terminal. The active DPI setting is marked `[*]`.
- Exit status: 1 when no device is found or on an I/O error (was 0 for no
  device), 2 for invalid usage. `--help` prints to stdout.
- The configuration block is handled as bytes with named offsets instead of
  a packed struct with bit-fields.
- The Makefile uses pkg-config and honours `CFLAGS`, `LDFLAGS`, `PREFIX` and
  `DESTDIR`.
- README rewritten: correct clone URL, working examples, honest model status.

### Fixed

- Crash when `--set-effect breathing7` was used without `--set-colors`, and
  for an empty list argument.
- `rave` wrote its mode and colors one byte too late and stored the second
  color over the first.
- `breathing` had no speed field; it is at offset 84.
- `breathing7` did not update its color counter.
- The lift-off distance is at offset 129, not 130.
- DPI values of 0 or above the sensor range wrapped around to other values.
- A failed debounce read was printed as "1 ms".
- The firmware string is printed with non-printable bytes replaced.
- HID error messages could be printed from an unterminated buffer.
- The device handle and HIDAPI are now released on every exit path.

### Removed

- The battery query is no longer sent by `--info`. It was sent to wired mice,
  while the wireless models it was meant for were never detected. The code is
  kept behind a per-device flag that no model sets.
- The compiled `gloriousctl` binary is no longer tracked in git.
- The `hexDump` helper copied from Stack Overflow, replaced by an own
  implementation.

## Earlier history

There were no releases before 0.2.0. Notable commits:

- 2025: experimental battery status for the Model O Wireless, Fedora
  installation notes.
- 2023: active DPI setting shown as the rank among enabled settings.
- 2022: compiler configurable through `CC`.
- 2021: Dream Machines DM5 detection, debounce time, cleaner types.
- 2020: initial tool by Marian Beermann with DPI, DPI colors and RGB effects.
