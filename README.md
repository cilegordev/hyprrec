# hyprcapture

Screenshot and screen recorder for [Hyprland](https://github.com/hyprwm/Hyprland), written in C++20 with plain Wayland, Cairo and Pango. It uses the same stack and look as [hyprstat](https://github.com/cilegordev/hyprstat), and hyprstat shows its recording state with pause and stop buttons.

## Features

- Screenshot to PNG without any external program
- Record to MP4, with pause and resume
- Capture a monitor, a dragged region, a window you click or the active window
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

## Uninstall

```bash
sudo ninja -C build uninstall
```

Your captures and configuration stay on disk.

## Configuration

Optional, in hyprlang syntax. Copy [`config/hyprcapture.conf`](config/hyprcapture.conf) to `~/.config/hypr/hyprcapture.conf`.

## Usage

| Command | Action |
|---|---|
| `hyprcapture` | Open the panel |
| `hyprcapture shot` | Screenshot of the focused monitor |
| `hyprcapture shot -r` | Screenshot of a region |
| `hyprcapture shot -W` | Screenshot of a window you click |
| `hyprcapture shot -w` | Screenshot of the active window |
| `hyprcapture start` | Start recording |
| `hyprcapture toggle -s` | Start or stop, with system audio |
| `hyprcapture pause` | Pause or resume |
| `hyprcapture stop` | Stop recording |
| `hyprcapture -h` | List all options |

## Troubleshooting

- A key binding does nothing: read `$XDG_RUNTIME_DIR/hyprcapture.log`.
- The panel appears in a screenshot: add the `layerrule` lines from the snippet.

<details>
<summary><b>Upgrade from hyprrec</b></summary>

hyprcapture was called hyprrec. Installing it does not remove or replace the old program.

1. Stop any recording.
2. Uninstall the old version from its build folder with `sudo ninja -C build uninstall`, then delete that folder with `rm -rf build`.
3. Rename your config if you have one: `mv ~/.config/hypr/hyprrec.conf ~/.config/hypr/hyprcapture.conf`
4. In `~/.config/hypr/hyprland.conf`, change `hyprrec` to `hyprcapture` in the `layerrule` and `bind` lines.
5. Build and install hyprcapture.

The recording state file is now `$XDG_RUNTIME_DIR/hyprcapture.state`. A hyprstat version that still looks for `hyprrec` does not show the recording buttons.

</details>

## Limitations

- A window is cut out of the monitor picture, so anything on top of it is captured too.
- A recording keeps the area it started with and does not follow a window that moves.
- A recorded monitor that changes size is cut or padded to the first size.
- A region cannot span two monitors.
- Screenshots are saved to a file and are not copied to the clipboard.

## Credits

The files in `protocols/` and `tests/*.xml` come from wlroots protocols, and keep their own license notices.

## License

GNU General Public License version 3, like hyprstat. See `LICENSE`.
