---
name: krdc-test
description: Test KRDC changes headlessly on X11 or Wayland. Runs smoke tests and scripted scenarios for RDP, VNC, SPICE and the test plugin against local servers that log the input they receive, plus offscreen unit tests. Use it whenever a change needs checking in the running app (input and keyboard routing, connection flow, dialogs, scaling, clipboard, resize, multi-monitor, HiDPI), for MR screenshots, or to write manual test steps for what can't run here.
---

# Testing KRDC

`scripts/krdc-test.sh` (paths are relative to this file) runs KRDC inside Xvfb or a headless
Wayland compositor. Each run gets a throwaway config and its own D-Bus, runtime dir and PipeWire
(null sink and source), so it never touches the desktop session, audio devices or
`~/.config/krdcrc`. Scenarios are bash "steps files" that call the helpers in
`scripts/helpers.sh`.

```sh
H=.agents/skills/krdc-test/scripts/krdc-test.sh
export KRDC_TEST_DIR=<a new directory of your own>
```

## Setup

1. Build: `cmake --build build -j$(nproc)`. The harness tests the checkout it lives in. For
   another worktree, set `KRDC_ROOT=<worktree>`, plus `KRDC_BUILD` if its build dir isn't
   `<worktree>/build`. A worktree without a build dir needs
   `cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug` first.
2. `$H check [feature...]` lists every missing tool with its Arch and Debian/Ubuntu package.
   The features are `x11`, `x11-screens`, `wayland`, `weston`, `rdp`, `krdp`, `vnc`, `vnc-log`,
   `spice`, `spice-guest-build`, `spice-guest`, `windows-build`, `windows`, `listen` and `unittest`. `run`, `server` and `smoke` do
   the same check and stop before starting anything.
3. If something is missing, don't install it yourself. Tell the user which packages each feature
   needs (quote the `check` lines), then go on with what is available. The package names are
   hints. If one doesn't exist on their distro, look up the command (`pacman -F`,
   `apt-file search`, `dnf provides`).

The Windows VM and the SPICE guest also need KVM access and a one-time image build. The SPICE guest
builds by itself (`$H spice-guest-build`, about 5 minutes). The Windows image is made from the
Windows Server evaluation VHDX, which the user has to download from Microsoft (see Servers).

## Parallel agents

Every agent needs its own `KRDC_TEST_DIR`. The harness won't start without one, and it refuses a
second `run` in a directory that is already in use. The directory holds `krdc.log`,
`session.log` (dbus/portal noise), `compositor.log`, `servers/*.log` and `shots/*.png`. Each
`run` clears `shots/`.

Servers start on a free port and print their URL. Always use the printed URL, never a port
number from an example or an earlier run. `smoke` stops this directory's servers before it
starts its own. Each run has its own display, compositor, D-Bus and audio, so runs never see
each other's input or windows.

`$H stop` stops everything started from your `KRDC_TEST_DIR`: a run that hangs or was started in
the background, the servers, and leftover `clip set` helpers. Never kill harness processes by
name (`pkill -f krdpserver`, `pkill -f clip`, `killall Xvfb`). That kills other agents' runs,
and `pkill -f` usually matches your own shell too.

Don't edit the skill while you use it for another task: other agents are running the same
files. If you need a variant, copy the script into your own directory, and mention in your
summary what the harness was missing.

Two things are shared:

- **The build dir.** Don't rebuild while another agent is testing with it. Agents that change
  code in parallel should each have their own worktree and build dir.
- **The VM images.** Several VMs can boot from one at once. A Windows VM takes 4 GB of RAM, the
  SPICE guest 1.5 GB.

Runs take 10–40 s (Windows about 2 min). Give the shell call a timeout of at least 150 s, or run
it in the background.

## Pick the method

| Change touches | Do this |
|---|---|
| Any protocol, quick sanity check | `$H smoke <proto>` |
| Main window, tabs, toolbar, menus, dialogs, focus | `run test://host steps.sh` (no server needed) |
| RDP code (`rdp/`) | `server rdp`, then `run` with your steps, then `events rdp` |
| VNC code (`vnc/`) | `server vnc-log`, then `run`, then `events vnc` |
| Keyboard layouts, keysym mapping | `KRDC_XKB=<layout>`, `server vnc` (qemu), then `events qemu-vnc` |
| SPICE input (`spice/`) | `server spice`, then `run`, then `events spice` |
| SPICE guest agent: resizing, clipboard, sound, microphone | `server spice-guest`, `examples/spice-guest.sh` |
| Wayland-specific code (`core/waylandinhibition*`, `platformName()` checks) | `KRDC_WAYLAND=kwin` with `run` or `smoke` |
| Clipboard, or the remote desktop following the window size | `server krdp`, `examples/resize-clipboard.sh` |
| Several monitors, HiDPI | `KRDC_SCREENS=2`, `KRDC_SCALE=2` with `run` |
| Real Windows behaviour (NLA logon, session start, Windows key) | `server windows`, `smoke windows` |
| Logic that doesn't need a window (state machines, parsing, key mapping) | unit test (below) |
| Plugin settings pages (Settings > Plugins) | `run -` with `action options_configure`; the pages are this build's |
| Behaviour only a real server has (RDP gateways, audio, drives) | build it, then give the user manual steps |

## Smoke tests

```sh
$H smoke test; $H smoke vnc; $H smoke rdp; $H smoke spice; $H smoke krdp; $H smoke wayland; $H smoke spice-guest
```

The protocol smoke tests connect, click into the view, type `hi` and press Ctrl+W. They pass if
the server got h, i, Ctrl and w and the tab is still open. The others work differently:

- `smoke krdp` checks resize and clipboard.
- `smoke windows` checks keys, resize and clipboard against the Windows VM.
- `smoke spice-guest` checks keys, resize, clipboard and sound against the SPICE guest.
- `smoke wayland` runs a full screen `test://` session and then `smoke vnc`, both on kwin.
- `smoke spice` falls back to checking that KRDC reaches the port if qemu lacks SPICE.

Run the smoke test for every protocol your change could affect. A shared change in `core/` or
`mainwindow.cpp` can affect all of them.

## Writing a scenario

```sh
URL=$($H server rdp | cut -d' ' -f1)
cat > $KRDC_TEST_DIR/steps.sh <<'EOF'
wait_log 'Authenticating' || exit 1
login secret
wait_connected || { shot failed; exit 1; }
focus_view               # click the middle of the window so the view has focus
key ctrl+alt+t
key 105                  # keycode 105 = Right Ctrl (host key); `key Control_R` also presses Left Ctrl
shot after
EOF
$H run "$URL" $KRDC_TEST_DIR/steps.sh
$H events rdp            # "key down Control_L", "button up 1", ...
$H stop                  # always stop servers when done
```

`run` exits with the steps file's exit status, so `|| exit 1` on waits makes failures show up.
Open the screenshots with your image-viewing tool, and check `krdc.log` for details.
`run - steps.sh` starts KRDC without a URL, on the New Connection tab. The `examples/` steps
files are working references.

Helpers available in steps files:

- `wait_log <ERE> [s]`, `wait_connected [s]`, `still_connected`, `wait_for <file> <ERE> [s]`,
  `poll <s> <command...>`
- `login [password]` fills the password dialog. `accept_certificate` presses Continue on Verify
  Certificate.
- `focus_view [x y]`, `focus [wid]`, `focus_window <title ERE>`, `click x y [button]`
- `click_window <title ERE> x y` clicks inside a dialog, for example on a tab. `window_id <title ERE>`
  prints a dialog's X window id for `shot_window`. The titles: `Connect to <host> — KRDC` (host
  settings before connecting), `Host Configuration — KRDC` (`action host_settings`),
  `Configure — KRDC` (`action options_configure`) and `<plugin> — KRDC` (a plugin's settings page).
- `key <xdotool keys>`, `type_text <text>`
- `shot <name>` captures the whole screen. `shot_window <name> [wid]` captures only KRDC; use it
  for MR images.
- `resize <w> <h>` resizes KRDC's window. `remote_size` prints the krdp, Windows or SPICE guest
  desktop size.
- `action <name>` triggers a KRDC action over D-Bus, whatever has focus. The names come from
  `actionCollection()`: `switch_fullscreen`, `minimize_fullscreen`, `disconnect`. Use it when
  keys would go to the remote desktop.
- KWin only: `window_state` prints `output=Virtual-1 fs=true min=false x y w h`.
  `move_window <x> <y>` moves the main window, for example onto another output.
  `restore_window` unminimizes and activates it.
- `clip_set <text>` and `clip_get` work on KRDC's side. `remote_clip_set` and `remote_clip_get`
  work on the server's side (`vnc-log`, `krdp`, `windows`, `spice-guest`).
- `audio_streams` prints `playback` and `record` for the audio streams KRDC has open.
- Windows guest: `win_ps <powershell>` runs as Administrator over SSH. `win_session <powershell>`
  runs in tester's RDP session (5–15 s per call). Also `windows_session_ready` and
  `windows_keylog_start`.
- SPICE guest: `spice_guest [-n] <command>` runs a shell command in tester's X session over SSH
  (`-n` in the background). `spice_guest -n 'speaker-test -c 2 -t sine -l 3'` plays sound,
  `spice_guest -n 'arecord -d 5 /tmp/mic.wav'` records from KRDC's microphone.
- `rdp_events`, `vnc_events`, `spice_events` (`server spice` and `server spice-guest`), `windows_events`
- Variables: `$WID`, `$KRDC_PID`, `$LOG`, `$SRV`, `$KRDC_URL`

Environment for `run` and `smoke`:

- `KRDC_RC=$'[Group]\nKey=value'` appends to the fresh `krdcrc`.
- `KRDC_HOST_RC=$'resolution=5\nwidth=1280\nheight=720'` sets per-host settings for the run's
  URL (the `[hostpreferences][<url>]` group, which is keyed by the exact URL). Use it rather
  than writing that group yourself, because server ports change between runs. Add
  `showConfigAgain=true` to get the host settings dialog on connect.
- `KRDC_XKB=de` sets the local keyboard layout (setxkbmap on X11, `kxkbrc` on kwin). Press keys
  by keycode with it (`key 24` is the physical Q key, `key 108+24` AltGr+Q), because key names
  may be looked up in the US layout.
- `KRDC_ARGS=--fullscreen` adds KRDC command line options.
- `KRDC_SCREEN=1920x1080` sets the size of each screen (default 1280x900).
- `KRDC_SCREENS=2` puts that many monitors side by side. On X11 this uses Xorg's dummy driver,
  because Xvfb can't do RandR monitors.
- `KRDC_SCALE=2` scales every screen (kwin output scale, or `QT_SCREEN_SCALE_FACTORS` on X11).
  `KRDC_SCALE=1.5,1.25` gives each screen its own scale.
- `KRDC_TIMEOUT` limits the whole run (default 90 s).
- `KRDC_PASSWORD` is the password `examples/connect.sh` logs in with (default `secret`).
- `QT_LOGGING_RULES` replaces the default `KRDC.debug=true`.
- `SPICE_DEBUG=1` adds spice-gtk's own debug output to `krdc.log`: channels, agent messages, and the
  settings it sends, such as `changing preferred compression to 7`.
- `KRDC_WRAPPER='gdb -q -batch -ex run -ex bt --args'` runs KRDC under a debugger or
  `valgrind`. The output goes to `krdc.log`.

`$H env` prints the environment `run` uses (config, plugins, logging) so you can run something
else the same way, such as a test that loads the plugins. It doesn't provide a display. Use
`QT_QPA_PLATFORM=offscreen`, or run the command from a steps file.

## Servers

- **`rdp`**: `freerdp-shadow-cli3` sharing a private 1024x768 Xvfb. It has no authentication, so
  any password works. The input it receives lands on that display and is logged with
  `xinput test-xi2`. `events rdp` decodes it, using the server's keymap, so read events before
  `stop`. To change what the remote shows, run X clients on the display it prints. It has no
  display control (the remote desktop doesn't follow the window size) and no clipboard, and it
  doesn't model Windows logon timing, NLA, gateways or drive redirection. Its certificate is
  trusted ahead of time, because the shadow server drops the TLS handshake while KRDC's Verify
  Certificate dialog is open. To test that dialog, delete `$KRDC_TEST_DIR/servers/rdp-trust`
  before `run`, and expect the connection to fail after you answer.
- **`krdp`**: `krdpserver` in its own headless kwin and PipeWire session. User `tester`, password
  `secret` (NLA). Its virtual monitor follows KRDC's window size (display control), and it has a
  clipboard. It doesn't log input, so use `rdp` for that. `KRDP_SIZE` sets the starting size
  (default 1024x768).
- **`windows`**: Windows Server evaluation in qemu/KVM (4 GB RAM). User `tester`, password
  `Krdc-test1` (NLA). Each `server windows` boots a throwaway snapshot in about 15 s. The guest
  has no network beyond the forwarded RDP and SSH ports. After `windows_keylog_start`,
  `events windows` lists the keys tester's session saw (`key down H`, `key down Control`). The
  image lives in `~/.local/share/krdc-test/windows` (override with `KRDC_WINDOWS_DIR`). If
  `check windows` reports it missing, ask the user for the evaluation VHDX, then run
  `$H windows-build <file.vhdx>` once. That takes a few minutes and 12 GB of disk. The
  evaluation expires 180 days after the build.
- **`vnc-log`**: `scripts/vnc-log-server.c` (libvncserver, 800x600, no password). It logs
  `key down 0x77 'w'` (X keysyms), button changes, `resize WxH` and the client clipboard
  (`cuttext`). Options after `server vnc-log`:
  - `--size WxH` sets the starting size.
  - `--redraw HZ|max` redraws constantly.
  - `--password PW` requires VNC authentication.
  - `--resize WxH[@MS]` resizes once, or every `MS` ms while a client is connected.

  The control FIFO `$KRDC_TEST_DIR/servers/vnc-log.in` takes `clip <text>`, `resize WxH`,
  `redraw HZ|max|0` and `cursor`.
- **`vnc`**: qemu's VNC server (720x400 SeaBIOS screen). Use it when you need a real third-party
  server. qemu turns the keysyms KRDC sends into physical keys with its own US keymap, so it shows
  layout bugs that `vnc-log` can't. `events qemu-vnc` lists them as qemu key names, like
  `events spice`.
- **`spice`**: qemu with SPICE and QXL (SeaBIOS screen). qemu traces the input it receives, and
  `events spice` decodes it as qemu key names (`key down h`, `key down ctrl`,
  `button down left`). It has no guest agent, so no resizing or clipboard, and no sound device.
- **`spice-guest`**: Debian in qemu/KVM, set up like a virt-manager VM: QXL, the SPICE agent
  (spice-vdagent in tester's X session: resizing, clipboard), a webdav channel (spice-webdavd, for
  shared folders), and an HDA sound card with a microphone. It boots a throwaway snapshot in about
  15 s; `server` returns once the agent runs. Input is traced like `spice`. It has no network
  beyond the forwarded SSH port. `spice_guest` runs commands in it, and `sudo` needs no password.
  The image lives in `~/.local/share/krdc-test/spice-guest` (override with `KRDC_SPICE_GUEST_DIR`).
  If `check spice-guest` reports it missing, run `$H spice-guest-build` once: it downloads Debian's
  cloud image (about 420 MB) and installs the guest packages with cloud-init
  (`scripts/spice-guest/user-data`). Delete `base.qcow2` and build again to add packages.
- **`listen [port]`**: a plain TCP listener, for URL and scheme handling checks.

For a server the harness doesn't have (TigerVNC's `Xvnc`, x11vnc, a qemu with other options),
start it yourself on `$($H port <base>)`, pick a base nobody else uses (6000 and up), check that
it really listens, and stop it yourself when you're done.

## Wayland

`KRDC_WAYLAND=kwin` on `run` or `smoke` runs KRDC with `QT_QPA_PLATFORM=wayland` on a headless
`kwin_wayland --virtual` instead of Xvfb. Steps files and helpers stay the same. Input goes
through `scripts/wl-input.c` (KWin fake input), window control through KWin scripts
(`kwin_js`), and screenshots through spectacle (`shot_window` captures the active window).

`KRDC_WAYLAND=weston` is for the rare check that KRDC copes with a compositor that lacks the
keyboard shortcuts inhibitor. Only waits and whole-screen shots work there.

## Unit tests

In-tree unit tests live in `autotests/`. Follow the rules in `autotests/README.md` before
adding one, and run them with `ctest --test-dir build --output-on-failure` (the build needs
`-DBUILD_TESTING=ON`, the default).

For throwaway logic checks that don't belong in the repo, copy `unittest/` to a directory of
your own (`U`), edit `krdc_unittest.cpp`, then run:

```sh
cmake -S $U -B $U/build -DKRDC_ROOT=$PWD && cmake --build $U/build && QT_QPA_PLATFORM=offscreen $U/build/krdc_unittest
```

It links `build/bin/libkrdccore.so` and has a `FakeConnection`: a `RemoteConnection` with
in-memory `HostSettings` that records the keys it sends. It needs a `RemoteView` only to test the
widget. To compile app or plugin sources in, pass `-DKRDC_EXTRA_SOURCES="mainwindow.cpp;..."`.
Plugin classes also need that plugin's libraries linked (FreeRDP 3, libvncclient, spice-client-glib). Don't add these scratch tests to the repo;
a check worth keeping goes in `autotests/` under its rules.

For realistic key routing through Qt's shortcut map, inject keys with
`QWindowSystemInterface::handleExtendedKeyEvent` (needs `Qt::GuiPrivate`, already linked).
`QTest::keyClick` bypasses shortcuts.

## Crashes

`run` sets `KDE_DEBUG=1`, so KCrash doesn't restart KRDC after a crash: the steps file sees
`$KRDC_PID` gone, and `coredumpctl` has the core dump. For a backtrace in the log, use
`KRDC_WRAPPER` with gdb (see above), or `QT_MESSAGE_PATTERN='%{message}%{if-fatal}%{backtrace depth=30}%{endif}'`
for Qt fatal messages. For memory errors, make an AddressSanitizer build in a directory of its
own (`cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DECM_ENABLE_SANITIZERS=address`) and
run with `KRDC_BUILD=$PWD/build-asan`.

## Pitfalls

- Never start `build/bin/krdc` yourself. Your shell may have the user's `DISPLAY` or
  `WAYLAND_DISPLAY`, and KRDC would open on their desktop. `run` gives it a private display.
- On Wayland, a minimize done by the compositor (a KWin script, the task bar) isn't reported to
  Qt, so KRDC never sees it. Minimize with `action minimize_fullscreen`, as the full screen
  toolbar's Minimize button does.
- On Wayland, KRDC can only set the local clipboard with input newer than the last local copy.
  After `clip_set`, click into the view (`focus_view`) before expecting server text locally.
- The logging category is `KRDC` for the app, core and plugins
  (`QT_LOGGING_RULES="KRDC.debug=true"`). `org.kde.krdc` matches nothing. Without
  `QT_FORCE_STDERR_LOGGING=1`, the output goes to the journal.
- X11 runs have no window manager. Windows have no decorations, aren't raised, and need explicit
  focus. Dialogs are separate top-level windows, so use `focus_window '<title>'` before typing
  into them.
- On X11, Qt sends the view focusOut/focusIn when a passive grab is held for more than about
  100 ms, so key-timing results can be intermittent. Repeat a key-routing scenario a few times
  before trusting it.
- To simulate a desktop-wide shortcut on X11, run a small Xlib client that does
  `XGrabKey(Mod4+e)` on the root window. Wait until it prints "ready" after `XSync`.
- X11 dialogs sometimes don't get Return or Escape without a window manager, so their buttons
  don't react. Click the button, or run the scenario with `KRDC_WAYLAND=kwin`.
- `type_text` types about 15 characters a second. For long text, put it on the clipboard with
  `clip_set` and use `action type_clipboard` or a paste, or raise `KRDC_TIMEOUT`.
- There's no keychain, so passwords are never saved. To test a wrong saved password, put the
  password in the URL: KRDC tries it first the same way.
- The protocol smoke tests need Ctrl+W to reach the server. Release branches older than 27.04
  close the tab instead, and the smoke test says so.
- To see exactly what the app forwards in the test plugin, add a temporary print in
  `TestConnection::handleKeyEvent` (`test/testconnection.cpp`), then revert it.

## When you can't test it here

Tell the user what was tested and what wasn't. Then give short manual steps with the exact
command and what to look for:

```sh
QT_LOGGING_RULES="KRDC.debug=true" QT_FORCE_STDERR_LOGGING=1 krdc 2>&1 | grep -E "<pattern>"
```

List the log lines you expect, in order, and what each one proves. If the user asks how to test
edge cases, give a numbered list they can work through and answer by number.
