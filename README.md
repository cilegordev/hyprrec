# hyprrec

Screenshot and screen recorder for Hyprland, with a command line tool and a small GTK window. It captures through `wlr-screencopy` and encodes with `ffmpeg`.

## Features

- Screenshot to PNG, with an optional delay
- Record the screen to MP4, with pause and resume
- Capture a monitor, the active window area or a region
- Record system audio or the microphone
- Show or hide the cursor
- GTK window with separate Screenshot and Screen Record tabs

## Requirements

- C, Meson, Ninja and pkg-config
- wayland-client and `wayland-scanner`
- A compositor with `wlr-screencopy`, such as Hyprland
- Bash, `ffmpeg` and jq
- GTK 3 and PyGObject, for `hyprrec-ui`
- Optional: libnotify, for notifications
- Optional: `pactl` and PulseAudio or PipeWire, for audio

## Install dependencies

Debian base:

```bash
sudo apt install gcc meson ninja-build pkg-config libwayland-dev libwayland-bin ffmpeg jq python3-gi gir1.2-gtk-3.0 libnotify-bin pulseaudio-utils
```

Fedora base:

```bash
sudo dnf install gcc meson ninja-build pkgconf-pkg-config wayland-devel ffmpeg-free jq python3-gobject gtk3 libnotify pulseaudio-utils
```

Arch base:

```bash
sudo pacman -S gcc meson ninja pkgconf wayland ffmpeg jq python-gobject gtk3 libnotify libpulse
```

## Build and install

Run these in the project directory.

```bash
meson setup build --prefix=/usr
meson compile -C build
sudo meson install -C build
```

## Test

There are no automated tests. To try it without installing, build it and run this in a Hyprland session.

```bash
PATH="$PWD/src:$PWD/build:$PATH" hyprrec-ui
```

## Uninstall

```bash
sudo ninja -C build uninstall
```

Your captures and `~/.config/hyprrec/` stay on disk.

## Configuration

`hyprrec-ui` saves its settings in `~/.config/hyprrec/ui.json`. The command line tool takes options only.

## Usage

| Command | Action |
|---|---|
| `hyprrec shot` | Screenshot to `~/Pictures` |
| `hyprrec` | Record to `~/Videos` |
| `hyprrec pause` | Pause or resume |
| `hyprrec stop` | Stop recording |
| `hyprrec -h` | List all options |

Example `hyprland.conf` key bindings:

```ini
bind = , Print, exec, hyprrec shot
bind = ALT, Print, exec, hyprrec shot -w
bind = SUPER SHIFT, R, exec, hyprrec toggle -s
```

## Troubleshooting

- `ffmpeg has no pulse input`: install an `ffmpeg` built with `--enable-libpulse`.
- A recording started from a key binding fails: read the log.

```bash
cat "$XDG_RUNTIME_DIR/hyprrec.log"
```

- A screenshot fails: run `hyprrec shot` in a terminal to see the error.

## Limitations

- The window area is fixed when the capture starts.
- System audio and microphone cannot be recorded together.
- Rotated monitors are not handled.
- Region selection by dragging is not available.

## Credits

- `protocols/wlr-screencopy-unstable-v1.xml` comes from wlroots protocols and keeps its own license notice.

## License

MIT. See `LICENSE`.
