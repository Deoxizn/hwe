# hwe — Hexciri Wallpaper Engine

HWE is a fork of [OWE](https://github.com/omacom/owe) (`omacom/owe` v0.2.21),
ported to Hexciri. Version `0.2.21+hwe.1`.

Clean break: there is no `owe` compatibility. The binaries are `hwe`,
`hwed`, `hwe-render`, and `hwe-idle`; the config lives in
`~/.config/hwe/`; sockets live under `$XDG_RUNTIME_DIR/hwe/`. Scripts that
called `owe` will not work against HWE.

All background videos play muted, always. There is no unmute option:
a wallpaper is not a video player.

`hwe` plays video files, `GIF`, and still images as the Hyprland background.
Video containers include `mp4`, `mkv`, `webm`, `mov`, `avi`, `mpeg`, `ts`, `wmv`, `flv`, `ogv`, and `3gp`.
It joins the Hexciri theme switch through existing contracts only.
It changes no packaged Hexciri file.

The `hwe next` command was dropped in the fork: Hexciri has no
`hexciri-theme-bg-next` helper (only `hexciri-theme-bg-generate`).

> This project is experimental. **Use it at your own risk.**
> See the [performance follow-up document](docs/performance-follow-up.md) for known issues and incomplete checks.

## Binaries

- `hwed` — policy daemon. It watches the background symlink, tracks Hyprland,
  lock, idle, DPMS, and battery state, and commands the renderer.
- `hwe-render` — C renderer. It owns all layer-shell surfaces while a
  moving background plays. It decodes video once through `libmpv` with
  hardware decode and draws N outputs. It draws a poster still as a
  static GL texture only in battery poster mode. The daemon stops it
  while a still background shows and gives the layer back to the shell.
- `hwe` — CLI. It controls every daemon and renderer function.
- `hwe-idle` — hypridle helper. It pauses on idle and resumes on activity.

## Install

Build from source with `packaging/install.sh` (no package-repository
entry exists for HWE; Hexciri delivers it with an update unit):

```bash
./packaging/install.sh
systemctl --user enable --now hwed.service
```

The theme-set hook (`hooks/theme-set.d/10-hwe-sync`) is not installed by
the script: Hexciri has no verified hook-install CLI yet. Install it by
hand once one exists.

The daemon also watches the background symlink directly.
A still with a theme loop beside it, `loops/<stem>.mp4` next to `<stem>.<ext>`, plays the loop in its place while Hyprland's animations are on and the machine is on AC power; the symlink keeps naming the still, and turning animations off or unplugging goes back to it.
The hook requests a refresh after the theme changes.

Or build from source, as below.

## Quick start

Install the build and runtime packages on Hexciri first. Packages already
installed are skipped:

```bash
sudo pacman -S --needed meson ninja gcc pkgconf wayland wayland-protocols libglvnd \
  libepoxy mpv ffmpeg systemd-libs socat python cmake qt6-declarative
```

Then build and install `hwe`:

```bash
./packaging/install.sh
hwe status
hwe set ~/Videos/loop.mp4
hwe pause
hwe resume
hwe always-animate on
```

## CLI reference

```bash
hwe set <path>            # Update the Hexciri background symlink
hwe current               # Show current background name
hwe refresh               # Re-read the background symlink now
hwe pause                 # Pause video manually
hwe resume                # Clear manual pause
hwe always-animate on|off # Force animation regardless of policy
hwe warm                  # Keep an idle decoder/GPU context ready for one minute
hwe intro-prepare <video> # Decode one intro offscreen and pause at its opening frame
hwe intro <video>         # Play a one-shot intro video and wait
hwe intro --start first-frame <video> # Start the intro on its own first frame
hwe intro --start first-frame --hold <video> # At login, hold it on its first frame until intro-play
hwe intro --start first-frame --print-shown <video> # Print shown once its first frame is on screen
hwe intro-play            # Play an intro held on its first frame
hwe status                # Daemon status as JSON
hwe config                # Effective config as JSON
hwe render-status         # Renderer status as JSON
hwe render <json>         # Send raw JSON to the renderer
hwe raw <json>            # Send raw JSON to the daemon
hwe reload-config         # Reload config.toml
hwe render-restart        # Restart the renderer process
hwe shutdown              # Stop the daemon
hwe --version             # Show the build version
```

The daemon accepts `--socket PATH` and `--verbose`.
The renderer accepts the same options.
The CLI accepts `--socket PATH` before the command.
The renderer socket and lock feed socket use the daemon socket directory.

```bash
hwed --socket "$XDG_RUNTIME_DIR/hwe-test/hwed.sock" --verbose
hwe --socket "$XDG_RUNTIME_DIR/hwe-test/hwed.sock" status
```

One daemon can run in each runtime directory.
An intro requires a still background and ends after 30 seconds at most.
The daemon accepts `--prepare-intro <video>` to start an offscreen, paused decode as it starts. The systemd unit does not resolve a login intro (Hexciri has no `hexciri-theme-bg-boot-intro` helper), so `--prepare-intro` only takes effect when passed explicitly. Preparation never plays the clip or consumes the login. Quickshell still starts the intro and reveals the desktop only when it is ready. While the prepared intro waits for that request, the daemon answers at once and leaves the still with the shell, which draws it by itself as it starts. When the request comes, the shell lets go of its still before the clip resumes, since its login cover hides the desktop until the intro moves, so the clip plays from its start once the shell is free to reveal it. A new background, a lost renderer, a lock or sleep, or 15 seconds without a request ends the wait, and the still is handed to the shell as usual.

The CLI accepts an absolute or relative intro path. `intro-prepare` warms one clip while the shell owns the still wallpaper; it never maps a preview or advances playback. A matching first-frame intro resumes that decoder, including when the theme staged a copy or renamed its directory. A changed clip falls back to an ordinary load. The prepared clip and idle context expire after one minute, and locking or sleeping releases them. After an intro the renderer unloads its media but keeps its context warm for that same window. `intro --start first-frame --refresh <video>` synchronizes the background symlink and starts playback in one request.
An intro starts from the current still by default (`--start still`). `--start first-frame` starts it on its own first frame instead, for a shell that leaves the background empty for it.

## IPC reference

Sockets live under `$XDG_RUNTIME_DIR/hwe/`. One JSON message uses one line.
Each command gets one JSON reply line.

### Daemon socket: `hwed.sock`

Commands:

- `{"cmd":"hello"}` — reply `{"status":"ok","version":1}`.
- `{"cmd":"status"}` — full daemon state: source path and kind, loaded path
  and kind, job and failure state, pause state, reason, Hyprland flags,
  battery, lock, and renderer liveness.
- `{"cmd":"config"}` — effective config values.
- `{"cmd":"set","path":"/abs/file"}` validates a local file and atomically updates the Hexciri background symlink.
- `{"cmd":"refresh"}` — re-resolve the symlink and load now. While an intro plays, a refresh that names the intro's own still file leaves it playing.
- `{"cmd":"pause"}` — set manual pause.
- `{"cmd":"resume"}` — clear manual pause.
- `{"cmd":"idle-pause"}` — set idle pause. It does not clear a manual pause.
- `{"cmd":"idle-resume"}` — clear idle pause.
- `{"cmd":"always-animate","value":true}` — force or release animation.
- `{"cmd":"reload-config"}` — reload `~/.config/hwe/config.toml`.
- `{"cmd":"render-status"}` — proxy the renderer status reply.
- `{"cmd":"render-restart"}` — restart `hwe-render` and reload current media. The reply has `"starting":true` when the new renderer needs more than 7 seconds. The daemon reloads the media when that renderer creates its socket.
- `{"cmd":"intro","path":"/abs/file.mp4"}` — play a one-shot intro video over a still background, muted. Reply means it started. Cancel with `intro-stop`. `"start":"first-frame"` starts it on its own first frame instead of from the still; `"start":"still"` is the default, and any other value is rejected. `"refresh":true` synchronizes the background symlink before starting. `"hold":true` keeps a prepared login intro on its first frame, paused, once the shell has let go, until `intro-play`, or for at most 3 seconds; any other intro ignores it.
- `{"cmd":"intro-play"}` — play an intro held on its first frame.
- `{"cmd":"intro-wait-shown"}` — reply `{"status":"ok","shown":true}` once the running intro's first frame is on screen, at once if it already is, or an error if the intro ends without one or none is running.
- `{"cmd":"warm"}` — keep the covered renderer ready for one minute.
- `{"cmd":"intro-prepare","path":"/abs/video.mp4"}` — prepare one paused intro offscreen.
- `{"cmd":"intro-status"}` — reply `{"running":bool,"result":"running|ok|error"}`.
- `{"cmd":"intro-stop"}` — cancel a running intro.
- `{"cmd":"shutdown"}` — stop the daemon.

### Renderer socket: `render.sock`

Commands:

- `{"cmd":"hello"}` — reply `{"status":"ok","version":1}`.
- `{"cmd":"load","path":"/abs/file","kind":"video|still"}` — load media. `"once":true` and `"mute":true` load a one-shot intro. `"prepare":true` decodes a paused opening frame offscreen instead.
- Add `"from":"/abs/still.png"` to a video load to fade that still into the video. Add `"hold":true` to keep the still opaque over the playing video until `transition-start`.
- Add `"async":true` to a still load for an immediate acknowledgement.
  Poll `status` until `ready` is true and `path` matches the request.
  An asynchronous still load has a 30-second deadline.
  A synchronous still load has a four-second deadline.
- `{"cmd":"cancel-load"}` cancels a pending still load and retains the current media.
- `{"cmd":"pause"}` — pause decode. The last frame stays presented.
- `{"cmd":"resume"}` — resume decode.
- `{"cmd":"stop"}` — unload all media.
- `{"cmd":"park"}` — unload all media while retaining the last wallpaper buffer and idle context.
- `{"cmd":"snapshot","path":"/abs/new.ppm"}` — save the current video frame for an outgoing wallpaper cover. Creates a new private PPM file and never overwrites an existing path. Prepared media and still transitions cannot be captured.
- `{"cmd":"status"}` reports the path, kind, pause state, outputs, `time_pos`, `hwdec`, and playback `error`.
- `{"cmd":"fade","ms":250}` — set the still fade length.
- `{"cmd":"transition-start"}` — start the fade of a held transition still.
- `{"cmd":"intro-show"}` — reveal a loaded intro once its outgoing still is ready.
- `{"cmd":"intro-start"}` — resume a prepared intro and play it once.
- `{"cmd":"intro-finish","path":"/abs/still.png","ms":750}` — fade the final intro frame into a still and hold it for the shell handoff.
- `{"cmd":"feed"}` — start muted video output to the lock feed.
- `{"cmd":"feed-stop"}` — stop the lock feed and release its buffers.
- `{"cmd":"skip","outputs":["DP-1"]}` — stop desktop swaps on the named outputs.

The daemon uses asynchronous still loads for posters and shell fallback.
Its `media_ready` field confirms readiness for `loaded_path`.
The renderer ignores transition paths that do not name readable local files.
Malformed replies terminate their connection.
Reply deadlines include all fragments of a reply.

## Examples

```bash
# Status through the raw socket
printf '{"cmd":"status"}\n' | socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/hwe/hwed.sock

# Load a video direct on the renderer
printf '{"cmd":"load","path":"/tmp/loop.mp4","kind":"video"}\n' \
  | socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/hwe/render.sock

# Pause through the daemon
hwe raw '{"cmd":"pause"}'
```

## Pause policy

The engine pauses for real interruptions (a fullscreen window, the lock
screen, monitor DPMS off, sleep) and, by default, when every active output
shows a window. Reasons in priority order:

1. `manual` pause from `hwe pause`.
2. `sleep` pauses playback before suspend.
3. `dpms-off` applies when every connected monitor reports a known off state.
   Missing DRM data falls back to Hyprland state.
4. `always-animate` bypasses the automatic pause rules below it.
5. `idle` pause from the `hwe-idle` helper.
6. `locked` follows logind or Hyprland session state.
7. `battery` holds or replaces playback while on battery. Off by default.
   Set `battery_mode = "pause"` to hold the current frame, or
   `battery_mode = "poster"` to show a still poster. `battery_poster = true`
   is the same as poster mode.
8. `blocklist` while a listed process runs. Off by default.
9. `fullscreen` applies when fullscreen windows cover all active outputs. Hidden workspaces do not count.
10. `occupied` applies when all active outputs have visible windows. On by default to
    save power on busy desktops. Set `occupied_workspace = false` to keep video loops
    moving while windows are open.

Idle pauses are optional. Wire the `hwe-idle` helper into `hypridle`
and it sets the idle pause. `hwe resume` clears only the manual pause,
so an idle resume never releases a manual pause.

To bypass automatic pause rules, run `hwe always-animate on`.
Manual pause, sleep and DPMS off still take precedence.

A locked session can keep video moving through the muted lock feed instead
of the desktop layer. The feed honors manual pause, sleep, DPMS, idle,
blocklist and battery pause/poster settings. The animation override bypasses
the automatic rules, but the feed still stops for manual pause, sleep and DPMS.
Fullscreen and occupied desktop windows do not stop the lock feed.
A lock screen can import `Hwe.LockFeed` and display a `LockFeed` item;
it should provide its own still fallback when the feed is inactive.

## GIF handling

Each `GIF` becomes cached muted `mp4` through one `ffmpeg` pass at first
select. Later selects serve from `~/.cache/hwe/gif/`. With
`battery_poster = true`, battery mode shows a poster frame from the
same cache.

The GIF and poster cache keeps the newest 512 MiB by default. Set
`cache_max_mb` in `[transcode]` to change the budget. `0` disables
eviction. The current conversion and its cached source are retained even when
they exceed the budget; older unused entries are evicted first.

## Audio

A video wallpaper plays its audio track through the default audio output.
One renderer serves every monitor, so the track plays once. Generated GIF
media is silent. Source files remain intact.

## Performance design

- A still background does not keep the renderer. `hwed` enables the shell
  background plugin, parks `hwe-render` 2 seconds later, and stops it after
  1 more minute. Then only the 4 MiB daemon runs. During the switch, the
  video holds its current frame. A video or GIF starts the renderer again.
- Video renders only when `libmpv` signals a new frame. The render rate
  tracks the media frame rate, not the display refresh rate. A fade draws
  on each frame callback until it ends. A still that stays on screen does
  not commit again.
- A looping video plays as a list of copies of the file (an mpv EDL), so
  its last frame runs into its first like any other frame. mpv's own file
  loop holds the last frame about one frame too long and then cuts the
  first one short. The file is opened once for all copies, and the
  reported position stays within one copy. Only MP4/MOV and Matroska/WebM
  files without audio, whose timestamps start at 0 and whose length is
  known, play this way; other files loop on their own as before.
- A switch from a still to a video crossfades. The renderer draws the
  outgoing still over the incoming video and fades it out.
- Video draws straight into the window framebuffer. No intermediate
  copy per frame per output.
- Video redraws wait for the compositor's frame callback. A blanked
  output stops the draw loop instead of stalling the event loop, and an
  output covered by a fullscreen window stops swapping buffers.
- A commit marks the surface opaque when the frame has no transparent
  pixel. This covers video frames, and a still with no transparent pixel
  after its fade. The compositor can then skip what is below the wallpaper
  and draw it without blending. While a still fades in, the surface has no
  opaque region, so the compositor blends it. A crossfade over video keeps
  the opaque region, because the video below it keeps the alpha at 1.
- Hardware decode is on by default. When OpenGL renders on Intel or AMD,
  the renderer decodes with `vaapi,vaapi-copy` and ignores
  `LIBVA_DRIVER_NAME=nvidia`, so a hybrid laptop decodes on the GPU that
  renders. On NVIDIA's proprietary driver, it uses the CUDA interop with
  `nvdec,nvdec-copy` so libmpv does not also initialize `libva-nvidia-driver`.
  A CUDA context holds that GPU in the P2 performance state for the whole
  process, so hwe-render sets `CUDA_DISABLE_PERF_BOOST=1` at startup unless
  the variable is already set. Drivers older than 580.105.08, and drivers
  that are not NVIDIA's, ignore it. `CUDA_DISABLE_PERF_BOOST=0`, for example
  in an `hwed.service` drop-in, restores the driver's P2 boost when a heavy
  wallpaper stutters.
  Nouveau decodes in software, because its VA-API driver crashes the
  renderer even when video firmware is installed. Other GPUs use
  `hwdec=auto-safe`. Override the decoder with the `HWE_HWDEC` environment
  variable.
- The renderer uses desktop OpenGL 3.2 or later. If the driver has no
  such context, as on some ARM SoCs, the renderer uses OpenGL ES 3.0 or later.
- `libmpv` runs without its lua scripts. The ytdl hook, stats overlay,
  console, and the other scripts only add threads and memory. Advanced
  mpv tuning uses `HWE_MPV_OPTIONS`, a semicolon separated list such as
  `demuxer-max-bytes=16MiB;hwdec-extra-frames=1`.
- Video uses mpv's `fast` profile (`bilinear` scaling without
  `correct-downscaling`) so frames render in a single direct pass with no
  intermediate FBOs. Set `HWE_MPV_OPTIONS="dscale=hermite;correct-downscaling=yes"`
  for multi-pass downscaling.
- Stills decode once at the size the cover crop needs, upload one texture,
  and then stop the frame loop. Paused video stops the loop too.
- Layer surfaces use `wp_fractional_scale_v1` and `wp_viewporter` when the
  compositor offers them. A 1.25 scale output draws 1.25x pixels, not the 2x
  that `wl_output.scale` alone would ask for. Without the protocols the
  renderer falls back to the integer `wl_output.scale`.
- Stills and video cover the output. Aspect ratio is preserved with a
  center crop, like `PreserveAspectCrop` in the Hexciri shell.
- The renderer returns freed large allocations to the OS. glibc keeps
  them resident by default, which inflates RSS by about 30 MiB with
  media buffers.
- Poster extraction and GIF transcode run in a worker thread. The
  daemon event loop never blocks on `ffmpeg`.
- The daemon sends pause and resume only when playback state changes.

## Recovery

For a black background, follow [the diagnostic steps](docs/troubleshooting.md).
Software decode still uses the GPU display path.
The guide covers GPU logs, swap failures, and an optional DRM DPMS diagnostic override.

`hwed` supervises `hwe-render`. A killed or crashed renderer is restarted
and the current media reloads. The daemon waits up to 7 seconds for a new
renderer and logs `hwe-render ready after N ms`. A renderer that needs more
time keeps running, and the daemon uses it when it creates its socket. If
the renderer has no socket 30 seconds after its start, the daemon stops it
and starts it again 30 seconds later. The daemon holds a `flock` on
`$XDG_RUNTIME_DIR/hwe/hwed.lock`, so a second instance refuses to start.

## Config

Copy `config/config.toml` to `~/.config/hwe/config.toml` and run
`hwe reload-config`. The installer does this once and never overwrites
an existing file.

The daemon uses `$XDG_CONFIG_HOME/hwe/config.toml` when `XDG_CONFIG_HOME` is set.
An invalid reload preserves the current configuration.
The journal identifies the file and line of a syntax error.
Unknown keys produce a warning.

| Section | Key | Default | Accepted values |
| --- | --- | --- | --- |
| `pause` | `fullscreen` | `true` | Boolean |
| `pause` | `occupied_workspace` | `true` | Boolean |
| `pause` | `battery_poster` | `false` | Boolean |
| `pause` | `battery_mode` | `"play"` | `"play"`, `"pause"`, `"poster"` |
| `pause` | `blocklist` | `[]` | At most 16 process names, at most 63 bytes per name |
| `transcode` | `gif_fps` | `20` | 5 to 50 |
| `transcode` | `gif_crf` | `20` | 0 to 51 |
| `transcode` | `max_width` | `2560` | 320 to 16384 |
| `transcode` | `max_height` | `1440` | 200 to 16384 |
| `transcode` | `cache_max_mb` | `512` | 0 to 65536 MiB |
| `render` | `fade_ms` | `250` | 0 to 2000 milliseconds |

Numeric values outside these limits use the nearest limit.
`battery_poster = true` takes precedence over `battery_mode`.
Set `battery_poster = false` to control battery behavior through `battery_mode` alone.
The blocklist accepts single-line and multiline arrays.
Quoted names can contain `#` and commas.
Oversized arrays and names cause a load error.
Each configuration line has a limit of 510 bytes before its newline.

To inspect the effective configuration and recent errors, run:

```bash
hwe config
journalctl --user -u hwed.service -n 100 --no-pager
```

## Local uninstall

To remove a source installation, run:

```bash
./packaging/uninstall.sh
```

The script restores the shell background plugin.
It retains the configuration and media cache.

## Build

```bash
meson setup build
ninja -C build
meson test -C build
```

The tests cover IPC framing, quoted paths, worker cancellation, atomic cache publication, display state, actual GIF conversion, still decode for PNG, JPEG, and AVIF, and pause policy after a rejected load.
The lock feed tests cover feed restarts, client pause state, frame ownership, DPMS, and transitions to still images.

The transition test reads actual OpenGL pixels from two offscreen output buffers with libmpv video playback.
It checks the blend, delayed frames, pause, cancellation, texture cleanup, unavailable outputs, and transition image timeouts.

```bash
meson test -C build transition --print-errorlogs
```

To build and test the QML lock feed plugin, use CMake with Qt 6 Quick and Qt 6 Test:

```bash
cmake -S qml-plugin -B build-qml -DBUILD_TESTING=ON
cmake --build build-qml
ctest --test-dir build-qml --output-on-failure
```

A system-wide install would place the plugin at `/usr/lib/qt6/qml/Hwe/LockFeed` (no such package exists for HWE yet).
The local installer uses `~/.local/lib/qt6/qml/Hwe/LockFeed`; add
`~/.local/lib/qt6/qml` to the consuming application's `QML_IMPORT_PATH`.
Installing the module does not change the lock screen's QML layout.

The plugin tests use an offscreen Qt platform and local sockets. They cover reconnects, fragmented messages, and descriptor ownership.

To run sanitizer checks, use a separate build directory:

```bash
meson setup build-sanitize -Db_sanitize=address,undefined -Db_lundef=false -Dwerror=true
meson test -C build-sanitize --print-errorlogs
```

`test/hwe-live-test` requires a running test daemon and a video wallpaper.
To check live playback and IPC, run `build/test/hwe-live-test`.

To build and test on arm64 and play video end to end, run:

```bash
test/e2e/run.sh
```

The script builds a Debian arm64 image in Docker and mounts the source tree read-only.
It runs both test suites, then starts a headless sway session with the real `hwed`, `hwe-render`, and `hwe` binaries.
It plays an H.264 clip and an HEVC clip and reads the output pixels with `grim`.
It checks colors, motion, pause, the snapshot, `hwe-live-test`, the switch between clips, and the shutdown.
The playback check runs 2 times, first with desktop OpenGL and then with OpenGL ES.
To test another platform, give it as the argument, for example `test/e2e/run.sh linux/amd64`.

On an x86_64 host, Docker runs the image through QEMU, so the host needs a binfmt rule for arm64.
Under QEMU, the script skips the `transition` test, because that test counts frames in fixed time windows and emulation is too slow for them.
The arm64 CI job runs on native hardware, so it runs the `transition` test too.
The container has no GPU. It uses Mesa llvmpipe and software decode, so it does not test hardware decode on ARM devices.

To run the playback check on a GPU driver, run:

```bash
test/e2e/run-gpu.sh
```

The script boots the arm64 test image in a QEMU virtual machine with a virtio GPU.
QEMU sends the guest's OpenGL calls to the host GPU through virglrenderer, so the frames come from the host GPU and not from llvmpipe.
QEMU runs in a Docker container that gets only the GPU render node, so the host needs no QEMU packages.
The check fails if the renderer reports llvmpipe.
To use a render node other than `/dev/dri/renderD128`, set `HWE_E2E_RENDER_NODE`.
The script stops the virtual machine after 30 minutes and fails the check.
To change this limit, set `HWE_E2E_VM_TIMEOUT` to a number of seconds.
The guest uses the virgl driver, so this run does not test ARM GPU drivers such as V3D, Panfrost, or Freedreno.
The guest image has the virgl VA-API driver, but QEMU 11.1 does not turn on virglrenderer video decode.
So the guest gets no decode profile and uses software decode.

Build and install deps: `meson`, `ninja`, `gcc`, `pkgconf`, `wayland`,
`wayland-protocols`, `libglvnd`, `libepoxy`, `mpv`, `ffmpeg`, `systemd-libs`,
`socat`, `python`, `cmake`, `qt6-declarative`.
Runtime deps: `mpv`, `ffmpeg`, `wayland`, `libglvnd`, `libepoxy`, `systemd-libs`, `socat`, `qt6-declarative`.

Docs: `docs/architecture.md`, `docs/theme-contract.md`, `docs/benchmarks.md`.
