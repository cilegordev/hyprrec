# hyprrec

Screenshot and screen recorder for [Hyprland](https://github.com/hyprwm/Hyprland), written in C++20 with plain Wayland, Cairo and Pango. It uses the same stack and look as [hyprstat](https://github.com/cilegordev/hyprstat), and hyprstat shows its recording state with pause and stop buttons.

## Features

- Screenshot to PNG without any external program
- Record to MP4, with pause and resume
- Capture a monitor, a dragged region, a window you click or the active window
- Window capture through `hyprland-toplevel-export`, so covered windows are captured in full
- Record system audio and the microphone, alone or mixed
- Frozen picture while selecting a screenshot region
- Liquid glass panel that follows your Hyprland border color and rounding
- Rotated and scaled monitors

## Requirements

- Hyprland (written against the 0.42.0 source)
- C++20 compiler, Meson 1.0 or newer, Ninja and pkg-config
- wayland-client, wayland-cursor, wayland-protocols and wayland-scanner
- pangocairo, libpulse-simple, jsoncpp, libsystemd and hyprlang 0.5.0 or newer
- `ffmpeg` at run time, for recording only
- Optional: PulseAudio or `pipewire-pulse`, for audio

## Install dependencies

Debian base:

```bash
sudo apt install g++ meson ninja-build pkg-config libwayland-dev wayland-protocols \
  libcairo2-dev libpango1.0-dev libpulse-dev libjsoncpp-dev libsystemd-dev libhyprlang-dev ffmpeg
```

Fedora base:

```bash
sudo dnf install gcc-c++ meson ninja-build pkgconf-pkg-config wayland-devel wayland-protocols-devel \
  cairo-devel pango-devel pulseaudio-libs-devel jsoncpp-devel systemd-devel hyprlang-devel ffmpeg-free
```

Arch base:

```bash
sudo pacman -S --needed base-devel meson ninja wayland wayland-protocols cairo pango \
  libpulse jsoncpp systemd-libs hyprlang ffmpeg
```

## Build and install

```bash
meson setup build --prefix=/usr
meson compile -C build
sudo meson install -C build
```

Add the lines from [`config/hyprland-snippet.conf`](config/hyprland-snippet.conf) to `~/.config/hypr/hyprland.conf`. The `noanim` rules keep the panel and the selection overlay out of your captures.

## Test

The test runs in a headless Sway session with a fake Hyprland IPC, so run it in a sandbox or container.

```bash
tests/run.sh build /tmp/out
```

Window capture is not covered because Sway has no `hyprland-toplevel-export`.

## Uninstall

```bash
sudo ninja -C build uninstall
```

Your captures and configuration stay on disk.

## Configuration

Optional, in hyprlang syntax. Copy [`config/hyprrec.conf`](config/hyprrec.conf) to `~/.config/hypr/hyprrec.conf`.

## Usage

| Command | Action |
|---|---|
| `hyprrec` | Open the panel |
| `hyprrec shot` | Screenshot of the focused monitor |
| `hyprrec shot -r` | Screenshot of a region |
| `hyprrec shot -W` | Screenshot of a window you click |
| `hyprrec shot -w` | Screenshot of the active window |
| `hyprrec start` | Start recording |
| `hyprrec toggle -s` | Start or stop, with system audio |
| `hyprrec pause` | Pause or resume |
| `hyprrec stop` | Stop recording |
| `hyprrec -h` | List all options |

## Troubleshooting

- A key binding does nothing: read `$XDG_RUNTIME_DIR/hyprrec.log`.
- The panel appears in a screenshot: add the `layerrule` lines from the snippet.

## Limitations

- A recorded window or monitor that changes size is cut or padded to the first size.
- A region cannot span two monitors.
- Screenshots are saved to a file and are not copied to the clipboard.

## Credits

The files in `protocols/` and `tests/*.xml` come from Hyprland, hyprland-protocols and wlroots protocols, and keep their own license notices.

## License

GNU General Public License version 3, like hyprstat. See `LICENSE`.
