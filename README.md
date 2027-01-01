# gloriousctl

A small command line utility to configure **Glorious Model O/O-/D** and a few
related SinoWealth based mice on Linux, without the vendor software.

The protocol is reverse engineered. Settings are stored in the mouse, so a
mistake can leave it with a configuration you did not intend; see
[Caveats](#caveats).

## What it does

- Show the current configuration: sensor, polling rate, lift-off distance,
  debounce time, DPI settings and RGB effect
- Set one to six DPI steps, their indicator colors and the active step
- Set the polling rate and the click debounce time
- Select an RGB effect and its colors, brightness and speed
- Show DPI changes made with the button on the mouse (`--listen`)

Not available: changing the lift-off distance (it is only displayed), button
remapping, macros and wireless mice.

## Supported mice

Writing is only enabled for a known combination of USB ID and firmware
version, because the same USB ID is used by unrelated products.

| Mouse | USB ID | Firmware | Status |
| --- | --- | --- | --- |
| Glorious Model O / O- (wired) | `258a:0036` | `V103` | Reading and a DPI selection write verified on hardware. Other settings are covered by tests against a recorded configuration. |
| Glorious Model D (wired) | `258a:0033` | `V102` | Same layout according to libratbag; not tested on hardware with this version. |
| Glorious Model O, old firmware | `258a:0027` | `V102` | As above. |
| Dream Machines DM5 Blink | `258a:0027` | `3106` | As above. |
| G-Wolves Hati | `258a:0027` | `V161` | Recognised and refused: it uses another report format. |
| Wireless Model O/O-/D/D- | `258a:2011` and others | | Not supported. See [mxw](https://github.com/korkje/mxw). |

A mouse with a supported USB ID but another firmware version can be read with
`--info`. Writing to it requires `--force`; try `--dry-run` first.

[libratbag](https://github.com/libratbag/libratbag) has a driver based on
further development of this code and, with Piper, a GUI.

## Build and install

Requirements: a C compiler, GNU make, pkg-config and HIDAPI with the hidraw
backend.

```bash
# Fedora
sudo dnf install gcc make pkgconf-pkg-config hidapi-devel
# Debian / Ubuntu
sudo apt install gcc make pkg-config libhidapi-dev

git clone https://github.com/tedsluis/gloriousctl.git
cd gloriousctl
make
make check                  # optional: runs the tests against a simulated mouse
sudo make install           # installs to /usr/local/bin
```

`make install` honours `PREFIX` and `DESTDIR`; `CFLAGS` and `LDFLAGS` are
passed to the compiler. `make HIDAPI=hidapi-libusb` selects the libusb
backend, which detaches the kernel driver while the tool runs and is therefore
impractical for a mouse.

### Access without sudo

```bash
sudo make install-udev
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=hidraw    # or unplug and replug the mouse
```

This installs [`udev/69-gloriousctl.rules`](udev/69-gloriousctl.rules). It
gives the logged-in user access to the configuration interface of the mouse
only, instead of making every interface world-writable. Reloading the rules is
not enough: they are applied when the device is added or triggered.

If you used the older `99-glorious.rules` with `MODE="0666"`, remove it.

## Usage

```text
gloriousctl --info                    show the configuration, change nothing
gloriousctl --list-devices            list connected supported mice
gloriousctl --listen                  show DPI changes made on the mouse
gloriousctl [--dry-run] --set-...     change settings
```

| Setting | Values |
| --- | --- |
| `--set-dpi DPI1,...` | one to six values in multiples of 100, up to the limit of the sensor (12000 for the Model O/D) |
| `--select-dpi N` | make DPI setting N, as numbered by `--info`, the active one |
| `--set-dpi-color RRGGBB,...` | indicator color of the first DPI settings |
| `--set-polling-rate HZ` | 125, 250, 500 or 1000 |
| `--set-debounce-time MS` | 4, 6, 8, 10, 12, 14 or 16 |
| `--set-effect NAME` | `off`, `glorious`, `single`, `breathing`, `breathing1`, `breathing7`, `tail`, `rave`, `wave` |
| `--set-colors RRGGBB,...` | one color for `single` and `breathing1`, one to seven for `breathing7`, two for `rave` |
| `--set-brightness 0-4` | `single`, `tail`, `rave`, `wave` |
| `--set-speed 1-3` | all effects except `off` and `single` |

Colors, brightness and speed apply to the effect given with `--set-effect`, or
to the effect that is active. Values you do not give keep their current
setting. An option an effect does not have is an error.

Other options: `--device PATH` (required when several mice are connected),
`--dry-run`, `--force`, `--verbose`, `--version`, `--help`.

Every value is validated before anything is sent to the mouse. Nothing is
written when the mouse already has the requested values. The exit status is 0
on success, 1 for a device or I/O error and 2 for invalid usage.

### Examples

```bash
gloriousctl --info

# Look before you write: prints the bytes that would change.
gloriousctl --dry-run --set-dpi 400,800,1600 --select-dpi 2

gloriousctl --set-dpi 400,800,1600 --select-dpi 2
gloriousctl --set-debounce-time 6
gloriousctl --set-effect single --set-colors FF0000 --set-brightness 3
gloriousctl --set-effect rave --set-colors FF0000,0000FF --set-speed 2
gloriousctl --set-speed 3             # change only the speed of the active effect
```

Output of `--info` for a wired Model O:

```text
Device:             Glorious Model O/O- (258a:0036)
Firmware version:   V103
Sensor:             PMW3360 (up to 12000 DPI)
Polling rate:       1000 Hz
Lift-off distance:  2 mm
XY DPI independent: no
[x] DPI setting 1: 400 DPI      #FFFF00
[x] DPI setting 2: 800 DPI      #0000FF
[*] DPI setting 3: 1600 DPI     #FF0000
[x] DPI setting 4: 3200 DPI     #00FF00
[ ] DPI setting 5: 100 DPI      #FF00FF
[ ] DPI setting 6: 100 DPI      #FF4600
  [*] active   [x] enabled   [ ] disabled
RGB effect:         Off
Debounce time:      10 ms
```

## Caveats

- This is not the vendor software. It modifies the persistent configuration of
  the controller in your mouse; there is a chance that this could leave the
  mouse in a bad state.
- `--set-dpi` switches a mouse that uses independent X/Y DPI back to one value
  per setting.
- The DPI indicator colors are written as RGB, the effect colors in the order
  the mouse model uses. If colors come out swapped on your model, please
  report it.
- `--listen` reads the configuration once to learn the sensor type and then
  only reads input reports.

## Development

`make check` builds the tool against `tests/mock/`, an in-memory mouse loaded
with a configuration recorded from a wired Model O (V103), and runs
`tests/run-tests.sh`. The tests assert on the exact bytes that would be
written. They need no hardware and no privileges.

See [CHANGELOG.md](CHANGELOG.md) for changes. `lsusb.txt` holds the USB and HID
descriptors of a Model D for reference.

Bug reports and hardware test results are welcome in the issue tracker.

## License

EUPL v1.2, see [LICENSE](LICENSE).
