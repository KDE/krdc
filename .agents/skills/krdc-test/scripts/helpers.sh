# Functions available to steps files run by `krdc-test.sh run`.
# $WID is the main window, $KRDC_PID the app, $LOG its stderr, $SHOTS the screenshot dir.

LOG=$KRDC_TEST_DIR/krdc.log
SHOTS=$KRDC_TEST_DIR/shots
SRV=$KRDC_TEST_DIR/servers

# Wayland runs (KRDC_WAYLAND=kwin) use the compositor's tools instead of xdotool/import:
# wl-input (KWin fake input), KWin scripts for windows, spectacle for shots.
wayland() { [ -n "${KRDC_WAYLAND:-}" ]; }

start_compositor() {
    local log=$KRDC_TEST_DIR/compositor.log size=${KRDC_SCREEN:-1280x900}
    case $KRDC_WAYLAND in
    # kwin has the keyboard shortcuts inhibitor and fake input; weston headless has neither.
    kwin) kwin_wayland --virtual --no-lockscreen --socket w --output-count "${KRDC_SCREENS:-1}" \
        --width "${size%x*}" --height "${size#*x}" > "$log" 2>&1 3>&- & ;;
    weston) weston --backend=headless --renderer=pixman --debug --socket=w --width="${size%x*}" --height="${size#*x}" > "$log" 2>&1 3>&- & ;;
    *) echo "KRDC_WAYLAND must be kwin or weston" >&2; return 1 ;;
    esac
    COMPOSITOR_PID=$!
    export WAYLAND_DISPLAY=w QT_QPA_PLATFORM=wayland
    local i
    for ((i = 0; i < 100; i++)); do
        # KWin scripts (kwin_js) need org.kde.KWin on the bus, which comes after the socket.
        if [ -S "$XDG_RUNTIME_DIR/w" ] && { [ "$KRDC_WAYLAND" != kwin ] ||
            gdbus call --session -d org.freedesktop.DBus -o /org/freedesktop/DBus -m org.freedesktop.DBus.NameHasOwner org.kde.KWin 2>/dev/null | grep -q true; }; then
            [ -n "${KRDC_SCALE:-}" ] && scale_outputs
            return 0
        fi
        sleep 0.1
    done
    echo "$KRDC_WAYLAND didn't start, see $log" >&2
    return 1
}

# Outputs are Virtual-0..N-1, side by side; scaling shrinks their logical width.
# KRDC_SCALE is one factor for all outputs, or one per output: 1.5,1.25
scale_outputs() {
    local args=() i x=0 scale w=${KRDC_SCREEN:-1280x900} scales
    w=${w%x*}
    IFS=, read -ra scales <<< "$KRDC_SCALE"
    for ((i = 0; i < ${KRDC_SCREENS:-1}; i++)); do
        scale=${scales[i]:-${scales[-1]}}
        args+=("output.Virtual-$i.scale.$scale" "output.Virtual-$i.position.$x,0")
        x=$(awk "BEGIN { print $x + int($w / $scale + 0.5) }")
    done
    kscreen-doctor "${args[@]}" > /dev/null 2>&1
}

need_kwin() { [ "$KRDC_WAYLAND" = kwin ] || { echo "$1 needs KRDC_WAYLAND=kwin" >&2; return 1; }; }

# kwin_js <code>: run a KWin script; prints what it print()s. `w` loops over KRDC's windows.
kwin_js() {
    local tag=KRDCJS$RANDOM file=$XDG_RUNTIME_DIR/$RANDOM.js id
    printf 'for (const w of workspace.windowList()) { if (w.resourceClass.indexOf("krdc") < 0) continue; %s }\nprint("%s end");\n' \
        "${1//PRINT/print(\"$tag\", }" "$tag" > "$file"
    id=$(gdbus call --session -d org.kde.KWin -o /Scripting -m org.kde.kwin.Scripting.loadScript "$file" "$tag" | grep -o '[0-9]\+')
    gdbus call --session -d org.kde.KWin -o "/Scripting/Script$id" -m org.kde.kwin.Script.run > /dev/null
    wait_for "$KRDC_TEST_DIR/compositor.log" "$tag end" 5 > /dev/null
    gdbus call --session -d org.kde.KWin -o /Scripting -m org.kde.kwin.Scripting.unloadScript "$tag" > /dev/null
    sed -n "/^js: $tag end$/d; s/^js: $tag //p" "$KRDC_TEST_DIR/compositor.log"
}

start_audio() {
    pipewire > /dev/null 2>&1 3>&- &
    AUDIO_PIDS=$!
    sleep 0.3
    wireplumber > /dev/null 2>&1 3>&- &
    AUDIO_PIDS+=" $!"
    pipewire-pulse > /dev/null 2>&1 3>&- &
    AUDIO_PIDS+=" $!"
}

start_krdc() {
    if [ -n "${KRDC_XKB:-}" ] && ! wayland; then
        setxkbmap "$KRDC_XKB" || { echo "KRDC_XKB needs setxkbmap (Arch: xorg-setxkbmap; Debian/Ubuntu: x11-xkb-utils)" >&2; exit 1; }
    fi
    # shellcheck disable=SC2086 # KRDC_WRAPPER and KRDC_ARGS are word lists
    if [ "$KRDC_URL" = - ]; then
        ${KRDC_WRAPPER:-} "$KRDC_BIN" ${KRDC_ARGS:-} > "$LOG" 2>&1 3>&- &
    else
        ${KRDC_WRAPPER:-} "$KRDC_BIN" ${KRDC_ARGS:-} "$KRDC_URL" > "$LOG" 2>&1 3>&- &
    fi
    KRDC_PID=$!
    local i
    for ((i = 0; i < 40; i++)); do
        if wayland; then
            # weston can't list windows: wait for the log instead.
            if [ "$KRDC_WAYLAND" = kwin ]; then
                [ -n "$(kwin_js 'PRINT w.caption);')" ] && WID=wayland
            else
                grep -q 'RemoteConnection\|KRDC' "$LOG" && WID=wayland
            fi
        else
            WID=$(xdotool search --onlyvisible --class krdc 2>/dev/null | head -1)
        fi
        [ -n "$WID" ] && break
        sleep 0.5
    done
    [ -n "$WID" ] || { echo "krdc window never appeared" >&2; tail -20 "$LOG" >&2; exit 1; }
    sleep 1
    focus
}

stop_krdc() {
    kill "$KRDC_PID" 2>/dev/null
    local i
    for ((i = 0; i < 30; i++)); do kill -0 "$KRDC_PID" 2>/dev/null || break; sleep 0.1; done
    kill -9 "$KRDC_PID" 2>/dev/null
    # shellcheck disable=SC2086
    [ -n "${AUDIO_PIDS:-}" ] && kill $AUDIO_PIDS 2>/dev/null
    if [ -n "${COMPOSITOR_PID:-}" ]; then
        kill "$COMPOSITOR_PID" 2>/dev/null
        wait "$COMPOSITOR_PID" 2>/dev/null
    fi
    return 0
}

# No window manager on X11: focus must be set by hand before keys arrive. KWin focuses new windows.
focus() {
    wayland && return 0
    xdotool windowfocus --sync "${1:-$WID}" 2>/dev/null || xdotool windowfocus "${1:-$WID}"
}

shot() {
    case ${KRDC_WAYLAND:-} in
    kwin) spectacle -b -n -f -o "$SHOTS/$1.png" > /dev/null 2>&1 ;;
    weston) (cd "$SHOTS" && weston-screenshooter > /dev/null 2>&1 && mv "$(ls -t wayland-screenshot-*.png | head -1)" "$1.png") ;;
    *) import -window root "$SHOTS/$1.png" ;;
    esac
    echo "shot: $SHOTS/$1.png"
}
# Just the KRDC window (no black background), for MR screenshots. On weston it's the whole screen.
shot_window() {
    case ${KRDC_WAYLAND:-} in
    kwin) spectacle -b -n -a -o "$SHOTS/$1.png" > /dev/null 2>&1; echo "shot: $SHOTS/$1.png" ;;
    weston) shot "$1" ;;
    *) import -window "${2:-$WID}" "$SHOTS/$1.png"; echo "shot: $SHOTS/$1.png" ;;
    esac
}

# key/type go to the focused window. Use keycodes (key 105 = Control_R) when left/right matters.
key() {
    if wayland; then need_kwin key && "$WL_INPUT" key "$@"; else xdotool key --delay 80 "$@"; fi
}
type_text() {
    if wayland; then need_kwin type_text && "$WL_INPUT" type --delay 60 "$1"; else xdotool type --delay 60 "$1"; fi
}
click() {
    if wayland; then need_kwin click && "$WL_INPUT" click "$@"; else xdotool mousemove "$1" "$2" click "${3:-1}"; fi
}

# Resize KRDC's main window (outer size on X11, frame size on KWin).
resize() {
    if wayland; then
        need_kwin resize || return 1
        kwin_js "if (!w.transient) { const g = w.frameGeometry; w.frameGeometry = {x: g.x, y: g.y, width: $1, height: $2}; }" > /dev/null
    else
        xdotool windowsize "$WID" "$1" "$2"
    fi
}

# Local clipboard (the session KRDC runs in). clip_set keeps a background owner until replaced.
clip_set() { "$CLIP" set "$1"; }
clip_get() { "$CLIP" get; }

# The `server` that $KRDC_URL points at (vnc-log, krdp, windows...), from the port it was started on.
url_server() {
    local port=${KRDC_URL##*:} f
    port=${port%%[!0-9]*}
    for f in "$SRV"/*.port; do
        [ "$(cat "$f" 2>/dev/null)" = "$port" ] && { basename "$f" .port; return 0; }
    done
    return 1
}

# The server's clipboard.
remote_clip_set() {
    case $(url_server) in
    vnc-log) echo "clip $1" > "$SRV/vnc-log.in" ;;
    krdp) krdp_env "$CLIP" set "$1" ;;
    windows) local quoted=${1//"'"/"''"}; win_session "Set-Clipboard -Value '$quoted'" ;;
    spice-guest) printf '%s' "$1" | spice_guest 'xclip -selection clipboard > /dev/null 2>&1' ;;
    *) echo "remote_clip_set: no clipboard for $KRDC_URL" >&2; return 1 ;;
    esac
}
remote_clip_get() {
    case $(url_server) in
    vnc-log) sed -n 's/^cuttext "\(.*\)"$/\1/p' "$SRV/vnc-log.log" | tail -1 ;;
    krdp) krdp_env "$CLIP" get ;;
    windows) win_session 'Get-Clipboard -Raw' ;;
    spice-guest) spice_guest 'xclip -selection clipboard -o' ;;
    *) echo "remote_clip_get: no clipboard for $KRDC_URL" >&2; return 1 ;;
    esac
}

# Run a command in the krdp server's Wayland session.
krdp_env() { XDG_RUNTIME_DIR=$(cat "$SRV/krdp-runtime") WAYLAND_DISPLAY=w DISPLAY= "$@"; }

# The server's desktop size, e.g. 1024x768 (krdp, Windows and the SPICE guest follow KRDC's resize requests).
remote_size() {
    case $(url_server) in
    windows) win_session 'Add-Type -AssemblyName System.Windows.Forms; $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds; "$($b.Width)x$($b.Height)"' ;;
    krdp) krdp_env wayland-info 2>/dev/null | sed -nE 's/.*logical_width: ([0-9]+), logical_height: ([0-9]+).*/\1x\2/p' | head -1 ;;
    spice-guest) spice_guest 'xrandr --current' | sed -nE 's/.* current ([0-9]+) x ([0-9]+),.*/\1x\2/p' ;;
    *) echo "remote_size: no desktop size for $KRDC_URL" >&2; return 1 ;;
    esac
}

# poll <seconds> <command...>: retry until the command succeeds.
poll() {
    local end=$((SECONDS + $1))
    while ((SECONDS < end)); do "${@:2}" && return 0; sleep 0.5; done
    return 1
}

# spice_guest [-n] <command>: a shell command in the SPICE guest's X session, as tester over SSH (sudo
# works without a password). Stdin is passed on. -n starts it in the background instead.
spice_guest() {
    local cmd
    if [ "$1" = -n ]; then
        cmd="nohup sh -c '${2//"'"/"'\\''"}' > /dev/null 2>&1 &"
    else
        cmd=$1
    fi
    ssh -q -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=5 \
        -i "$GUEST_DIR/id_ed25519" -p "$(cat "$SRV/spice-guest.ssh")" tester@127.0.0.1 \
        "export DISPLAY=:0 XDG_RUNTIME_DIR=/run/user/\$(id -u); $cmd"
}

# audio_streams: KRDC's open audio streams in the run's PipeWire, "playback" and/or "record".
audio_streams() {
    pactl list sink-inputs 2>/dev/null | grep -q 'application.process.binary = "krdc"' && echo playback
    pactl list source-outputs 2>/dev/null | grep -q 'application.process.binary = "krdc"' && echo record
    return 0
}

# PowerShell in the Windows VM, as Administrator over SSH (a service session: no desktop or clipboard).
win_ps() {
    ssh -n -q -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=5 \
        -i "$WIN_DIR/id_ed25519" -p "$(cat "$SRV/windows.ssh")" Administrator@127.0.0.1 \
        "powershell -NoProfile -NonInteractive -EncodedCommand $(printf '%s' "\$ProgressPreference = 'SilentlyContinue'; $1" | iconv -t UTF-16LE | base64 -w0)" | tr -d '\r'
}

# win_session [-n] <powershell>: run in tester's RDP session (clipboard, screen, input), through a
# scheduled task. Prints its output; -n starts it in the background instead.
win_session() {
    local wait=1 name=run
    [ "$1" = -n ] && { wait=; name=bg$RANDOM; shift; }
    win_ps "
New-Item -ItemType Directory C:\\krdc -Force | Out-Null
[IO.File]::WriteAllText('C:\\krdc\\$name.ps1', [Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('$(printf '%s' "$1" | base64 -w0)')))
Remove-Item C:\\krdc\\$name.out -ErrorAction SilentlyContinue
\$action = New-ScheduledTaskAction -Execute powershell.exe -Argument '-NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -Command \"& C:\\krdc\\$name.ps1 *> C:\\krdc\\$name.out\"'
Register-ScheduledTask krdc-$name -Action \$action -Principal (New-ScheduledTaskPrincipal -UserId tester -LogonType Interactive) -Force | Out-Null
Start-ScheduledTask krdc-$name
if ('$wait') {
    \$i = 0
    do { Start-Sleep -Milliseconds 200; \$i++ } while (((Get-ScheduledTask krdc-$name).State -ne 'Ready' -or -not (Test-Path C:\\krdc\\$name.out)) -and \$i -lt 150)
    Get-Content C:\\krdc\\$name.out
}"
}

# True once tester's desktop (explorer) is running, so win_session has a session to run in.
windows_session_ready() { [ "$(win_ps "@(Get-Process explorer -IncludeUserName -ErrorAction SilentlyContinue | Where-Object UserName -like '*\\tester').Count")" -gt 0 ] 2>/dev/null; }

# Key presses in tester's session, logged by windows/keylog.ps1: "key down H".
windows_keylog_start() {
    win_session -n "$(cat "$(dirname "$KRDC_HELPERS")/windows/keylog.ps1")"
    poll 30 windows_keylog_running || { echo "Windows key logger didn't start" >&2; return 1; }
}
windows_keylog_running() { [ "$(win_ps 'Test-Path C:\krdc\keys.txt')" = True ]; }
windows_events() { win_ps 'Get-Content C:\krdc\keys.txt -ErrorAction SilentlyContinue'; }

# wait_for <file> <ERE> [seconds]: block until the file has a matching line.
wait_for() {
    local i
    for ((i = 0; i < ${3:-20} * 10; i++)); do
        grep -qE "$2" "$1" 2>/dev/null && return 0
        sleep 0.1
    done
    echo "timed out waiting for /$2/ in $1" >&2
    return 1
}
wait_log() { wait_for "$LOG" "$1" "${2:-20}"; }
# Anchored to MainWindow's status line: protocol threads also log "RemoteConnection::Connected <details>" before the first frame.
wait_connected() { wait_log 'RemoteConnection::Connected$' "${1:-30}"; }
# True if the session hasn't left Connected since it last got there.
still_connected() { awk '/RemoteConnection::Connected$/{c=1} /RemoteConnection::Disconnect(ing|ed)$/{c=0} END{exit !c}' "$LOG"; }

# Activate a top-level window (dialog) whose title matches, e.g. focus_window 'Password'.
focus_window() {
    local w i
    for ((i = 0; i < ${2:-10} * 10; i++)); do
        if wayland; then
            need_kwin focus_window || return 1
            [ -n "$(kwin_js "if (/$1/.test(w.caption)) { workspace.activeWindow = w; PRINT w.caption); }")" ] && return 0
        else
            w=$(xdotool search --onlyvisible --name "$1" 2>/dev/null | head -1)
            [ -n "$w" ] && { focus "$w"; return 0; }
        fi
        sleep 0.1
    done
    echo "no window named /$1/" >&2
    return 1
}

# window_id <title ERE> [seconds]: print the X window id of a top-level window (dialog), for shot_window.
# Titles: "Connect to <host> — KRDC" (host settings before connecting), "Host Configuration — KRDC"
# (action host_settings), "Configure — KRDC" (action options_configure), "<plugin> — KRDC" (its settings page).
window_id() {
    local w i
    for ((i = 0; i < ${2:-10} * 10; i++)); do
        w=$(xdotool search --onlyvisible --name "$1" 2>/dev/null | tail -1)
        [ -n "$w" ] && { echo "$w"; return 0; }
        sleep 0.1
    done
    echo "no window named /$1/" >&2
    return 1
}

# click_window <title ERE> <x> <y> [button]: click at x,y inside a window's client area, e.g. a dialog's tab.
click_window() {
    local X Y WIDTH HEIGHT w
    if wayland; then
        need_kwin click_window || return 1
        read -r X Y < <(kwin_js "if (/$1/.test(w.caption)) { workspace.activeWindow = w; const g = w.clientGeometry; PRINT Math.round(g.x), Math.round(g.y)); }")
        [ -n "$X" ] || { echo "no window named /$1/" >&2; return 1; }
    else
        w=$(window_id "$1") || return 1
        focus "$w"
        eval "$(xdotool getwindowgeometry --shell "$w")"
    fi
    click $((X + $2)) $((Y + $3)) "${4:-1}"
    sleep 0.3
}

# Fill the RDP/VNC password dialog. Remember-password is left as is (keychain is unavailable anyway).
login() {
    focus_window 'Password' 15 || return 1
    type_text "${1:-secret}"
    key Return
}

# Answer RDP's "Verify Certificate" question with Continue (Cancel is the default button).
accept_certificate() {
    focus_window 'Verify Certificate' "${1:-10}" || return 1
    key alt+c
}

# Point inside the remote view (centre of the window by default) and click so it takes focus.
focus_view() {
    local X Y WIDTH HEIGHT
    if wayland; then
        need_kwin focus_view || return 1
        # The main window, activated: after a dialog closes KWin may leave nothing active.
        read -r X Y WIDTH HEIGHT < <(kwin_js 'if (!w.transient) { workspace.activeWindow = w; const g = w.clientGeometry; PRINT Math.round(g.x), Math.round(g.y), Math.round(g.width), Math.round(g.height)); }')
    else
        eval "$(xdotool getwindowgeometry --shell "$WID")"
    fi
    click $((X + ${1:-WIDTH / 2})) $((Y + ${2:-HEIGHT / 2}))
    sleep 0.3
}

# window_state: KWin's view of the main window: "output=Virtual-1 fs=true min=false x y w h".
window_state() {
    need_kwin window_state || return 1
    kwin_js 'if (!w.transient) { const g = w.frameGeometry; PRINT "output=" + w.output.name, "fs=" + w.fullScreen, "min=" + w.minimized, Math.round(g.x), Math.round(g.y), Math.round(g.width), Math.round(g.height)); }'
}
# action <name>: trigger a KRDC action over D-Bus (KXmlGui exports them), whatever has focus.
# Names are the actionCollection() names: switch_fullscreen, minimize_fullscreen, disconnect...
action() {
    local name pid
    for name in $(gdbus call --session -d org.freedesktop.DBus -o /org/freedesktop/DBus -m org.freedesktop.DBus.ListNames | grep -o "':[0-9.]*'" | tr -d "'"); do
        pid=$(gdbus call --session -d org.freedesktop.DBus -o /org/freedesktop/DBus -m org.freedesktop.DBus.GetConnectionUnixProcessID "$name" 2>/dev/null | grep -o '[0-9]\+' | tail -1)
        # Under KRDC_WRAPPER=gdb..., KRDC is the wrapper's child.
        if [ -n "$pid" ] && { [ "$pid" = "$KRDC_PID" ] || [ "$(ps -o ppid= -p "$pid" | tr -d ' ')" = "$KRDC_PID" ]; }; then
            gdbus call --session -d "$name" -o "/krdc/MainWindow_1/actions/$1" -m org.qtproject.Qt.QAction.trigger > /dev/null
            return
        fi
    done
    echo "action: KRDC isn't on the session bus" >&2
    return 1
}
# Restore and activate a minimized main window, like clicking it in the task bar (KWin only).
restore_window() {
    need_kwin restore_window && kwin_js 'if (!w.transient) { w.minimized = false; workspace.activeWindow = w; }' > /dev/null
    sleep 1
}
# move_window <x> <y>: move the main window, e.g. onto another output (KWin only).
move_window() {
    need_kwin move_window && kwin_js "if (!w.transient) { workspace.activeWindow = w; const g = w.frameGeometry; w.frameGeometry = {x: $1, y: $2, width: g.width, height: g.height}; }" > /dev/null
    sleep 0.5
}

# Readable input log for the `server rdp` display: "key down Control_L", "button up 1".
# Key names come from the server's keymap, so read it before `stop`.
rdp_events() {
    [ -f "$SRV/rdp-input.log" ] || return 0
    local keymap
    keymap=$(DISPLAY=:$(cat "$SRV/rdp.display" 2>/dev/null) xmodmap -pke 2>/dev/null)
    awk -v km="$keymap" '
        BEGIN { n = split(km, lines, "\n"); for (i = 1; i <= n; i++) { split(lines[i], f, " "); if (f[4] != "") sym[f[2]] = f[4] } }
        /^EVENT type 13 /{ ev = "key down" } /^EVENT type 14 /{ ev = "key up" }
        /^EVENT type 15 /{ ev = "button down" } /^EVENT type 16 /{ ev = "button up" }
        /^EVENT type/ && !/type 1[3-6] /{ ev = "" }
        /detail:/ && ev != "" { d = $2; print ev, (ev ~ /key/ && (d in sym)) ? sym[d] : d; ev = "" }
    ' "$SRV/rdp-input.log"
}

# Same for `server vnc-log`: "key down 0x77 'w'", "pointer 400 262 mask 1", "cuttext ...".
vnc_events() { grep -sE '^(key|pointer|cuttext|client)' "$SRV/vnc-log.log" || true; }

# Same for `server spice` and `server vnc` (qemu input traces): "key down h", "key down ctrl",
# "button down left". The names are qemu's, for the physical key it maps the input to.
spice_events() { qemu_events "$SRV/spice-input.log"; }
qemu_vnc_events() { qemu_events "$SRV/qemu-vnc-input.log"; }
# tr: qemu keeps its write offset when run_krdc truncates the trace, leaving NULs at the start.
qemu_events() {
    [ -f "$1" ] || return 0
    tr -d '\000' < "$1" | sed -nE \
        -e 's/^input_event_key_qcode .*key qcode ([^,]+), down 1$/key down \1/p' \
        -e 's/^input_event_key_qcode .*key qcode ([^,]+), down 0$/key up \1/p' \
        -e 's/^input_event_btn .*button ([^,]+), down 1$/button down \1/p' \
        -e 's/^input_event_btn .*button ([^,]+), down 0$/button up \1/p'
}
