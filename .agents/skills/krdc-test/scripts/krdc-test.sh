#!/bin/bash
# Headless test harness for KRDC. See ../SKILL.md.
#
#   krdc-test.sh check [feature...]       # missing tools and packages; no feature = all
#   krdc-test.sh smoke test|vnc|rdp|spice|spice-guest|krdp|windows|wayland
#   krdc-test.sh server vnc|vnc-log|rdp|krdp|windows|spice|spice-guest|listen [args]   # prints the URL
#   krdc-test.sh run <url|-> <steps.sh>
#   krdc-test.sh events rdp|vnc|qemu-vnc|spice|windows   # input the server received in the last run
#   krdc-test.sh stop                     # stop this KRDC_TEST_DIR's run, servers and clipboard helpers
#   krdc-test.sh env                      # the environment `run` starts KRDC in
#   krdc-test.sh port <base>              # a free port from base up, for a server of your own
#   krdc-test.sh windows-build <evaluation .vhdx>   # one-time Windows Server VM setup
#   krdc-test.sh spice-guest-build        # one-time Linux SPICE guest setup (downloads Debian's cloud image)
#
# Everything except `check`, `port` and the builds needs KRDC_TEST_DIR: a directory of your own, one per agent.

set -u

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=${KRDC_ROOT:-$(git -C "$SCRIPT_DIR" rev-parse --show-toplevel)}
BUILD=${KRDC_BUILD:-$ROOT/build}
WIN_DIR=${KRDC_WINDOWS_DIR:-$HOME/.local/share/krdc-test/windows}
WIN_PASSWORD=Krdc-test1
GUEST_DIR=${KRDC_SPICE_GUEST_DIR:-$HOME/.local/share/krdc-test/spice-guest}
GUEST_IMAGE=https://cloud.debian.org/images/cloud/trixie/latest/debian-13-generic-amd64.qcow2

die() { echo "krdc-test: $*" >&2; exit 1; }

# ---- Dependencies ----

# deps <feature>: one "kind name|purpose|Arch package|Debian/Ubuntu package" per line.
# kind: cmd (on PATH), file (glob exists), pc (pkg-config module), test (shell condition).
deps() {
    case $1 in
    core) cat <<'EOF'
cmd dbus-run-session|private D-Bus session|dbus|dbus
cmd gdbus|D-Bus calls|glib2|libglib2.0-bin
cmd ss|port checks|iproute2|iproute2
cmd flock|run lock|util-linux|util-linux
cmd pipewire|private audio server|pipewire|pipewire
cmd wireplumber|PipeWire session manager|wireplumber|wireplumber
cmd pipewire-pulse|PulseAudio server for FreeRDP|pipewire-pulse|pipewire-pulse
cmd cc|C compiler for the helper tools|gcc|build-essential
cmd pkg-config|helper tool build flags|pkgconf|pkgconf
cmd wayland-scanner|Wayland protocol code generator|wayland|libwayland-bin
pc wayland-client|Wayland client headers|wayland|libwayland-dev
pc x11|Xlib headers|libx11|libx11-dev
pc xkbcommon|xkbcommon headers|libxkbcommon|libxkbcommon-dev
file /usr/share/wayland-protocols/staging/ext-data-control/ext-data-control-v1.xml|clipboard protocol (wayland-protocols 1.39 or later)|wayland-protocols|wayland-protocols
file /usr/share/plasma-wayland-protocols/fake-input.xml|KWin fake input protocol|plasma-wayland-protocols|plasma-wayland-protocols
EOF
    [ -x "$BUILD/bin/krdc" ] || echo "test false|KRDC build in $BUILD: cmake --build $BUILD -j\$(nproc)|-|-" ;;
    x11) deps core; cat <<'EOF'
cmd Xvfb|virtual X server|xorg-server-xvfb|xvfb
cmd xdotool|X11 input and window control|xdotool|xdotool
cmd import|screenshots (ImageMagick)|imagemagick|imagemagick
EOF
    ;;
    x11-screens) deps x11; cat <<'EOF'
cmd Xorg|X server for several monitors|xorg-server|xserver-xorg-core
file /usr/lib/xorg/modules/drivers/dummy_drv.so|Xorg dummy video driver|xf86-video-dummy|xserver-xorg-video-dummy
cmd xrandr|monitor layout|xorg-xrandr|x11-xserver-utils
EOF
    ;;
    wayland) deps core; cat <<'EOF'
cmd kwin_wayland|headless compositor|kwin|kwin-wayland
cmd spectacle|screenshots|spectacle|kde-spectacle
cmd kscreen-doctor|output scale (KRDC_SCALE)|libkscreen|libkf6screen-bin
EOF
    ;;
    weston) deps core; cat <<'EOF'
cmd weston|compositor without shortcut inhibition|weston|weston
cmd weston-screenshooter|screenshots|weston|weston
EOF
    ;;
    rdp) cat <<'EOF'
cmd Xvfb|display the RDP server shares|xorg-server-xvfb|xvfb
cmd freerdp-shadow-cli3|RDP server (FreeRDP 3 shadow)|freerdp|freerdp3-shadow-x11
cmd xfreerdp3|records the server certificate|freerdp|freerdp3-x11
cmd xinput|input log|xorg-xinput|xinput
cmd xsetroot|server background|xorg-xsetroot|x11-xserver-utils
cmd xmodmap|key names in the input log|xorg-xmodmap|x11-xserver-utils
cmd stdbuf|unbuffered input log|coreutils|coreutils
EOF
    ;;
    krdp) deps wayland; cat <<'EOF'
cmd krdpserver|RDP server (KDE)|krdp|krdp
cmd xfreerdp3|records the server certificate|freerdp|freerdp3-x11
cmd openssl|server certificate|openssl|openssl
cmd wayland-info|remote desktop size|wayland-utils|wayland-utils
EOF
    ;;
    vnc) echo "cmd qemu-system-x86_64|VNC server (qemu)|qemu-system-x86|qemu-system-x86" ;;
    vnc-log) cat <<'EOF'
cmd cc|C compiler|gcc|build-essential
pc libvncserver|logging VNC server|libvncserver|libvncserver-dev
EOF
    ;;
    spice) cat <<'EOF'
cmd qemu-system-x86_64|SPICE server (qemu)|qemu-system-x86|qemu-system-x86
test qemu_has_spice|qemu SPICE and QXL modules|qemu-ui-spice-core qemu-hw-display-qxl|qemu-system-modules-spice
EOF
    ;;
    windows-vm) cat <<'EOF'
cmd qemu-system-x86_64|Windows VM|qemu-system-x86|qemu-system-x86
test [ -w /dev/kvm ]|KVM access: add the user to the kvm group|-|-
cmd ssh|guest commands|openssh|openssh-client
cmd openssl|reads the guest's RDP certificate|openssl|openssl
cmd iconv|encodes guest commands|glibc|libc-bin
EOF
    ;;
    windows-build) deps windows-vm; cat <<'EOF'
cmd qemu-img|disk image conversion|qemu-img|qemu-utils
test ovmf CODE > /dev/null|UEFI firmware (OVMF, 4 MB build)|edk2-ovmf|ovmf
cmd ssh-keygen|guest login key|openssh|openssh-client
cmd mkfs.vfat|setup disk|dosfstools|dosfstools
cmd mcopy|setup disk|mtools|mtools
cmd flock|build lock|util-linux|util-linux
EOF
    ;;
    spice-guest-vm) deps spice; cat <<'EOF'
test [ -w /dev/kvm ]|KVM access: add the user to the kvm group|-|-
test qemu_has_spice_guest|qemu SPICE agent channel and audio modules|qemu-chardev-spice qemu-audio-spice|qemu-system-modules-spice
cmd ssh|guest commands|openssh|openssh-client
cmd pactl|lists KRDC's audio streams (audio_streams)|libpulse|pulseaudio-utils
EOF
    ;;
    spice-guest-build) deps spice-guest-vm; cat <<'EOF'
cmd qemu-img|disk image conversion|qemu-img|qemu-utils
cmd curl|downloads the Debian cloud image|curl|curl
cmd sha512sum|checks the download|coreutils|coreutils
cmd ssh-keygen|guest login key|openssh|openssh-client
cmd flock|build lock|util-linux|util-linux
EOF
    ;;
    spice-guest) deps spice-guest-vm
        echo "test [ -f \"\$GUEST_DIR/base.qcow2\" ]|SPICE guest image in $GUEST_DIR: run spice-guest-build|-|-" ;;
    windows) deps windows-vm
        echo "test [ -f \"\$WIN_DIR/base.qcow2\" ]|Windows image in $WIN_DIR: ask the user for the Windows Server evaluation VHDX from Microsoft, then run windows-build|-|-" ;;
    listen) echo "cmd python3|TCP listener|python|python3" ;;
    unittest) cat <<'EOF'
cmd cmake|build system|cmake|cmake
file /usr/lib/cmake/Qt6GuiPrivate /usr/lib/*/cmake/Qt6GuiPrivate /usr/lib64/cmake/Qt6GuiPrivate|Qt private headers|qt6-base|qt6-base-private-dev
EOF
    ;;
    *) return 1 ;;
    esac
}
FEATURES="x11 x11-screens wayland weston rdp krdp vnc vnc-log spice spice-guest-build spice-guest windows-build windows listen unittest"

qemu_has_spice() {
    # The subshell keeps the segfault notice qemu gives without the module quiet.
    (timeout 2 qemu-system-x86_64 -machine none -nodefaults -display none -spice port=0,disable-ticketing=on -S; r=$?; exit $r) > /dev/null 2>&1
    [ $? = 124 ] && qemu-system-x86_64 -device help 2> /dev/null | grep -q '"qxl"'
}

qemu_has_spice_guest() { # module backends aren't listed by -chardev help, so start one
    (timeout 2 qemu-system-x86_64 -machine none -nodefaults -display none -spice port=0,disable-ticketing=on \
        -chardev spicevmc,id=v,name=vdagent -audiodev spice,id=a -S; r=$?; exit $r) > /dev/null 2>&1
    [ $? = 124 ]
}

ovmf() { # CODE|VARS: the 4 MB UEFI firmware file
    local f
    for f in /usr/share/edk2/x64/OVMF_$1.4m.fd /usr/share/OVMF/OVMF_$1_4M.fd /usr/share/edk2/ovmf/OVMF_$1.fd; do
        [ -f "$f" ] && { echo "$f"; return 0; }
    done
    return 1
}

# missing <feature>: print what the feature lacks, one line each; fail if anything does.
missing() {
    local kind rest name what arch deb ok g rc=0
    while read -r kind rest; do
        IFS='|' read -r name what arch deb <<< "$rest"
        case $kind in
        cmd) command -v "$name" > /dev/null; ok=$? ;;
        file) ok=1; for g in $name; do [ -e "$g" ] && ok=0; done ;;
        pc) pkg-config --exists "$name" 2> /dev/null; ok=$? ;;
        test) eval "$name" 2> /dev/null; ok=$?; name= ;;
        esac
        [ "$ok" = 0 ] && continue
        rc=1
        if [ "$arch" = - ]; then
            echo "  ${name:+$name: }$what"
        else
            echo "  ${name:+$name: }$what (Arch: $arch; Debian/Ubuntu: $deb)"
        fi
    done < <(deps "$1")
    return $rc
}

# need <feature...>: fail with the missing tools before anything starts.
need() {
    local f out rc=0
    for f in "$@"; do
        out=$(missing "$f") && continue
        echo "krdc-test: missing for $f:" >&2
        echo "$out" >&2
        rc=1
    done
    [ $rc = 0 ] || echo "krdc-test: ask the user to install these; 'krdc-test.sh check' lists everything" >&2
    return $rc
}

check() { # [feature...]
    local f out rc=0 features=${*:-$FEATURES}
    for f in $features; do
        [[ " $FEATURES " == *" $f "* ]] || die "unknown feature '$f'; features: $FEATURES"
    done
    for f in $features; do
        if out=$(missing "$f"); then
            echo "$f: ok"
        else
            echo "$f: missing"
            echo "$out"
            rc=1
        fi
    done
    return $rc
}

# ---- State ----

init_state() {
    [ -n "${KRDC_TEST_DIR:-}" ] || die "set KRDC_TEST_DIR to a directory of your own (one per agent running tests)"
    mkdir -p "$KRDC_TEST_DIR/shots" "$KRDC_TEST_DIR/servers" || die "can't create $KRDC_TEST_DIR"
    DIR=$(cd "$KRDC_TEST_DIR" && pwd)
    SRV=$DIR/servers
    export KRDC_TEST_DIR=$DIR
}

# Xvfb 26 reports a 1280x1024 RandR monitor, whatever -screen says, unless -crtcs is given.
xvfb_crtcs() { Xvfb -help 2>&1 | grep -q -- -crtcs && echo "-crtcs 1"; }

remember_pid() { echo "$1 $2" >> "$SRV/pids"; }

port_busy() { ss -Hltn "sport = :$1" | grep -q .; }

free_port() { # base: the first port from base up that nothing listens on
    local p
    for ((p = $1; p < $1 + 200; p++)); do
        port_busy "$p" || { echo "$p"; return 0; }
    done
    return 1
}

# listener_is <port> <pid>: true if pid, or a process under it, listens on port.
listener_is() {
    local p
    for p in $(ss -Hltnp "sport = :$1" | grep -o 'pid=[0-9]*' | cut -d= -f2); do
        while [ -n "$p" ] && [ "$p" -gt 1 ]; do
            [ "$p" = "$2" ] && return 0
            p=$(ps -o ppid= -p "$p" 2> /dev/null | tr -d ' ')
        done
    done
    return 1
}

# start_server <name> <base port> <launch> [seconds]: run "launch PORT" on a free port. launch starts
# the server in the background and sets PID, plus KILL if stopping it takes more than `kill PID`, and
# BIND_FAILED if the server logs this ERE instead of exiting when it can't listen. Retries on the
# next port when another process takes this one first, so parallel runs never share a server.
start_server() {
    local name=$1 base=$2 launch=$3 try port rc i
    for try in 1 2 3 4 5; do
        port=$(free_port "$base") || die "no free port from $base"
        PID= KILL= BIND_FAILED=
        $launch "$port"
        rc=$?
        if [ $rc = 0 ] && [ -n "$PID" ]; then
            for ((i = 0; i < ${4:-10} * 10; i++)); do
                if listener_is "$port" "$PID"; then
                    remember_pid "${KILL:-$PID}" "$name"
                    echo "$port" > "$SRV/$name.port"
                    PORT=$port
                    return 0
                fi
                kill -0 "$PID" 2> /dev/null || break
                [ -n "$BIND_FAILED" ] && grep -qsE "$BIND_FAILED" "$SRV/$name.log" && { rc=75; break; }
                sleep 0.1
            done
            kill -- "${KILL:-$PID}" 2> /dev/null
        fi
        [ $rc = 75 ] || port_busy "$port" || die "$name didn't start, see $SRV/$name.log"
        base=$((port + 1 + RANDOM % 5)) # losers of a race spread out
    done
    die "$name: ports from $base kept being taken by other processes"
}

# wait_display <file>: print ":N" once an X server started with -displayfd has written N to file.
wait_display() {
    local i n
    for ((i = 0; i < 100; i++)); do
        { read -r n < "$1"; } 2> /dev/null && [ -n "$n" ] && { echo ":$n"; return 0; }
        sleep 0.1
    done
    return 1
}

setup_env() { # [url]
    local home=$DIR/home
    rm -rf "$home" "$DIR/plugins"
    mkdir -p "$home/.config" "$home/.local/share" "$home/.cache" "$DIR/plugins/krdc/kcms"
    ln -sf "$BUILD"/bin/krdc_*plugin.so "$DIR/plugins/krdc/"
    # The plugins' settings pages; without these, Settings shows the installed version's.
    ln -sf "$BUILD"/bin/libkcm_krdc_*plugin.so "$DIR/plugins/krdc/kcms/"
    cat > "$home/.config/krdcrc" <<'EOF'
[General]
ShowPreferencesForNewConnections=false
RememberSessions=false

[Plugins]
krdc_testpluginEnabled=true
EOF
    if compgen -G "$SRV/rdp-trust/freerdp/server/*.pem" > /dev/null; then
        mkdir -p "$home/.config/freerdp/server"
        cp "$SRV"/rdp-trust/freerdp/server/*.pem "$home/.config/freerdp/server/"
    fi
    write_audio_config "$home/.config"
    [ -n "${KRDC_RC:-}" ] && printf '\n%s\n' "$KRDC_RC" >> "$home/.config/krdcrc"
    # KRDC keys host settings by the URL without its password or trailing slash.
    if [ -n "${KRDC_HOST_RC:-}" ] && [ -n "${1:-}" ] && [ "$1" != - ]; then
        printf '\n[hostpreferences][%s]\n%s\n' "$(sed -E 's#^([a-z]+://[^:@/]*):[^@/]*@#\1@#; s#/$##' <<< "$1")" \
            "$KRDC_HOST_RC" >> "$home/.config/krdcrc"
    fi
    [ -n "${KRDC_XKB:-}" ] && printf '[Layout]\nLayoutList=%s\nUse=true\n' "$KRDC_XKB" > "$home/.config/kxkbrc"
    # Breeze light so screenshots have sane colours without a desktop session.
    if [ -f /usr/share/color-schemes/BreezeLight.colors ]; then
        { cat /usr/share/color-schemes/BreezeLight.colors
          printf '\n[General]\nColorScheme=BreezeLight\n\n[KDE]\nwidgetStyle=Breeze\n\n[Icons]\nTheme=breeze\n'
        } > "$home/.config/kdeglobals"
    fi
}

# PipeWire with a null sink and source and no hardware. Without an audio server FreeRDP's
# microphone channel fails the session.
write_audio_config() { # config dir
    mkdir -p "$1/pipewire/pipewire.conf.d" "$1/wireplumber/wireplumber.conf.d"
    cat > "$1/pipewire/pipewire.conf.d/krdc-null.conf" <<'EOF'
context.objects = [
    { factory = adapter args = { factory.name = support.null-audio-sink node.name = krdc-null-sink media.class = Audio/Sink audio.position = [ FL FR ] } }
    { factory = adapter args = { factory.name = support.null-audio-sink node.name = krdc-null-source media.class = Audio/Source/Virtual audio.position = [ FL FR ] } }
]
EOF
    cat > "$1/wireplumber/wireplumber.conf.d/krdc-no-hardware.conf" <<'EOF'
wireplumber.profiles = {
    main = { monitor.alsa = disabled, monitor.alsa-midi = disabled, monitor.bluez = disabled, monitor.bluez.seat-monitoring = disabled, monitor.v4l2 = disabled, monitor.libcamera = disabled }
}
EOF
}

print_env() {
    cat <<EOF
unset WAYLAND_DISPLAY
export QT_QPA_PLATFORM=xcb
export HOME=$DIR/home XDG_CONFIG_HOME=$DIR/home/.config XDG_DATA_HOME=$DIR/home/.local/share XDG_CACHE_HOME=$DIR/home/.cache
export LD_LIBRARY_PATH=$BUILD/bin QT_PLUGIN_PATH=$DIR/plugins
export QT_FORCE_STDERR_LOGGING=1 QT_LOGGING_RULES='${QT_LOGGING_RULES:-KRDC.debug=true}'
# No Kerberos: the system krb5.conf may name a real realm, and NLA would try its KDC first.
export KRB5_CONFIG=/dev/null
# No KCrash: a crash ends the run with a core dump (coredumpctl) instead of restarting KRDC.
export KDE_DEBUG=1
EOF
}

# ---- Servers ----

launch_qemu_vnc() {
    qemu-system-x86_64 -display none -vnc "127.0.0.1:$(($1 - 5900))" -m 64 -nodefaults -vga std \
        -trace 'input_event_key_qcode',file="$SRV/qemu-vnc-input.log" -trace 'input_event_btn',file="$SRV/qemu-vnc-input.log" \
        -daemonize -pidfile "$SRV/qemu-vnc-$1.pid" > "$SRV/vnc.log" 2>&1 || return 1
    PID=$(cat "$SRV/qemu-vnc-$1.pid")
}
server_vnc() { # qemu's built-in VNC server showing the SeaBIOS screen (720x400); input traced to qemu-vnc-input.log
    need vnc || exit 1
    start_server vnc 5901 launch_qemu_vnc
    echo "vnc://127.0.0.1:$PORT"
}

launch_vnc_log() {
    "$SRV/vnc-log-server" "$1" "$SRV/vnc-log.in" "${VNC_LOG_ARGS[@]}" >> "$SRV/vnc-log.log" 2>&1 < /dev/null &
    PID=$!
}
server_vnc_log() { # [options]: libvncserver that logs key, pointer and clipboard events
    need vnc-log || exit 1
    local bin=$SRV/vnc-log-server
    if [ ! -x "$bin" ] || [ "$SCRIPT_DIR/vnc-log-server.c" -nt "$bin" ]; then
        cc -O2 -o "$bin" "$SCRIPT_DIR/vnc-log-server.c" $(pkg-config --cflags --libs libvncserver) || die "vnc-log-server build failed"
    fi
    : > "$SRV/vnc-log.log"
    rm -f "$SRV/vnc-log.in"
    mkfifo "$SRV/vnc-log.in"
    VNC_LOG_ARGS=("$@")
    start_server vnc-log 5921 launch_vnc_log
    echo "vnc://127.0.0.1:$PORT   events: $SRV/vnc-log.log   control: $SRV/vnc-log.in"
}

# RDP servers drop the TLS handshake while KRDC's "Verify Certificate" dialog is open, so
# record the certificate up front; setup_env puts it in KRDC's FreeRDP store.
trust_rdp_certificate() { # port password
    rm -f "$SRV/rdp-trust/freerdp/server/127.0.0.1_$1.pem"
    HOME=$SRV/rdp-trust XDG_CONFIG_HOME=$SRV/rdp-trust KRB5_CONFIG=/dev/null timeout 20 xfreerdp3 /v:127.0.0.1:$1 \
        /u:tester /p:"$2" /cert:tofu +auth-only > /dev/null 2>&1
}

launch_rdp() {
    HOME=$SRV/rdp-home DISPLAY=$RDP_DISPLAY freerdp-shadow-cli3 /port:"$1" \
        /bind-address:127.0.0.1 -auth > "$SRV/rdp.log" 2>&1 &
    PID=$!
}
server_rdp() { # freerdp-shadow-cli3 sharing a private Xvfb; input logged with xinput
    need rdp || exit 1
    rm -f "$SRV/rdp.display"
    # shellcheck disable=SC2046
    Xvfb -displayfd 9 -screen 0 1024x768x24 $(xvfb_crtcs) -nolisten tcp 9> "$SRV/rdp.display" > "$SRV/rdp-xvfb.log" 2>&1 &
    remember_pid $! rdp-xvfb
    RDP_DISPLAY=$(wait_display "$SRV/rdp.display") || die "Xvfb didn't start, see $SRV/rdp-xvfb.log"
    DISPLAY=$RDP_DISPLAY xsetroot -solid '#2a6fb0' 2> /dev/null
    : > "$SRV/rdp-input.log"
    DISPLAY=$RDP_DISPLAY stdbuf -oL xinput test-xi2 --root >> "$SRV/rdp-input.log" 2>&1 &
    remember_pid $! rdp-xinput
    mkdir -p "$SRV/rdp-home"
    start_server rdp 3390 launch_rdp
    trust_rdp_certificate "$PORT" x
    echo "rdp://tester@127.0.0.1:$PORT   display: $RDP_DISPLAY   events: $SRV/rdp-input.log"
}

launch_qemu_spice() {
    qemu-system-x86_64 -display none -vga qxl -m 64 -nodefaults \
        -spice port="$1",addr=127.0.0.1,disable-ticketing=on \
        -trace 'input_event_key_qcode',file="$SRV/spice-input.log" -trace 'input_event_btn',file="$SRV/spice-input.log" \
        -daemonize -pidfile "$SRV/qemu-spice-$1.pid" > "$SRV/spice.log" 2>&1 || return 1
    PID=$(cat "$SRV/qemu-spice-$1.pid")
}
server_spice() { # qemu SPICE server; input it receives is traced to spice-input.log
    # Exit 2 tells `smoke spice` to fall back to a plain listener.
    need spice || exit 2
    start_server spice 5941 launch_qemu_spice
    echo "spice://127.0.0.1:$PORT"
}

launch_krdp() {
    XDG_RUNTIME_DIR=$KRDP_RUNTIME HOME=$SRV/krdp/home XDG_CONFIG_HOME=$SRV/krdp/home/.config WAYLAND_DISPLAY= DISPLAY= setsid dbus-run-session -- bash -c '
        kwin_wayland --virtual --no-lockscreen --socket w --width "${1%x*}" --height "${1#*x}" &
        for i in $(seq 100); do [ -S "$XDG_RUNTIME_DIR/w" ] && break; sleep 0.1; done
        export WAYLAND_DISPLAY=w
        pipewire & sleep 0.5; wireplumber &
        QT_FORCE_STDERR_LOGGING=1 krdpserver --plasma -u tester -p secret --address 127.0.0.1 --port "$3" \
            --virtual-monitor "$1@1" --certificate "$2/cert.pem" --certificate-key "$2/key.pem" &
        wait' _ "${KRDP_SIZE:-1024x768}" "$SRV/krdp" "$1" > "$SRV/krdp.log" 2>&1 < /dev/null &
    PID=$!
    KILL=-$! # the whole session
    BIND_FAILED='Unable to listen'
}
server_krdp() { # krdpserver in a headless kwin + pipewire session: NLA login, display control, clipboard
    need krdp || exit 1
    mkdir -p "$SRV/krdp/home"
    write_audio_config "$SRV/krdp/home/.config"
    [ -f "$SRV/krdp/cert.pem" ] || openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj /CN=krdc-test \
        -keyout "$SRV/krdp/key.pem" -out "$SRV/krdp/cert.pem" 2> /dev/null || die "openssl failed"
    # Short runtime dir: Wayland socket paths must fit in 108 bytes. stop_servers removes it.
    KRDP_RUNTIME=$(mktemp -d "${TMPDIR:-/tmp}/krdcsrv.XXXX")
    echo "$KRDP_RUNTIME" > "$SRV/krdp-runtime"
    start_server krdp 3410 launch_krdp 20
    trust_rdp_certificate "$PORT" secret
    echo "rdp://tester@127.0.0.1:$PORT   password: secret"
}

windows_qemu() { # disk rdp-port ssh-port [qemu args]: the Windows VM; only RDP and SSH reach it, via localhost
    local disk=$1 rdp=$2 ssh=$3 code=$WIN_DIR/OVMF_CODE.fd
    shift 3
    [ -f "$code" ] || code=$(ovmf CODE)
    qemu-system-x86_64 -name krdc-test-windows -enable-kvm -machine q35 -cpu host -smp 4 -m 4096 \
        -drive if=pflash,format=raw,readonly=on,file="$code" \
        -drive if=pflash,format=raw,file="$WIN_DIR/OVMF_VARS.fd" \
        -drive file="$disk",if=none,id=disk -device ahci,id=ahci -device ide-hd,drive=disk,bus=ahci.0 \
        -device qemu-xhci -device usb-tablet \
        -netdev user,id=net,restrict=${WIN_RESTRICT:-on},hostfwd=tcp:127.0.0.1:$rdp-:3389,hostfwd=tcp:127.0.0.1:$ssh-:22 \
        -device e1000e,netdev=net -vga std -display none "$@"
}

windows_build() { # image: turn a sysprepped Windows Server evaluation image (.vhdx, .vhd, .qcow2) into the test VM
    local src=$1 disk=$WIN_DIR/building.qcow2 img=$WIN_DIR/setup.img pid i
    [ -f "$src" ] || die "windows-build <Windows Server evaluation .vhdx>"
    need windows-build || exit 1
    mkdir -p "$WIN_DIR"
    exec 9> "$WIN_DIR/build.lock"
    flock -n 9 || die "another windows-build is running"
    [ -e "$WIN_DIR/base.qcow2" ] && die "$WIN_DIR/base.qcow2 exists; delete it to rebuild"
    qemu-img convert -O qcow2 "$src" "$disk" || die "can't convert $src"
    [ -f "$WIN_DIR/id_ed25519" ] || ssh-keygen -q -t ed25519 -N '' -C krdc-test-windows -f "$WIN_DIR/id_ed25519"
    cp "$(ovmf CODE)" "$WIN_DIR/OVMF_CODE.fd"
    cp "$(ovmf VARS)" "$WIN_DIR/OVMF_VARS.fd"
    # First boot looks for an answer file on removable media; the script it runs shuts the VM down.
    rm -f "$img"
    mkfs.vfat -C -n KRDCSETUP "$img" 16384 > /dev/null
    mcopy -i "$img" "$SCRIPT_DIR/windows/Autounattend.xml" ::/Autounattend.xml
    mcopy -i "$img" "$SCRIPT_DIR/windows/Autounattend.xml" ::/Unattend.xml
    mcopy -i "$img" "$SCRIPT_DIR/windows/setup.ps1" "$WIN_DIR/id_ed25519.pub" ::/
    echo "krdc-test: installing Windows; the VM powers off when it's done (a few minutes)"
    WIN_RESTRICT=off windows_qemu "$disk" "$(free_port 3430)" "$(free_port 2222)" \
        -drive file="$img",if=none,id=usb,format=raw -device usb-storage,drive=usb,removable=on > "$WIN_DIR/build.log" 2>&1 &
    pid=$!
    for ((i = 0; i < 1800; i++)); do kill -0 $pid 2> /dev/null || break; sleep 1; done
    kill $pid 2> /dev/null && die "setup didn't finish in 30 minutes; $disk is left for inspection"
    mtype -i "$img" ::/krdc-setup.log 2> /dev/null | grep -q 'krdc-setup done' ||
        die "setup script didn't run; $disk is left for inspection"
    rm -f "$img"
    mv "$disk" "$WIN_DIR/base.qcow2"
    chmod a-w "$WIN_DIR/base.qcow2"
    echo "krdc-test: Windows test VM ready in $WIN_DIR"
}

launch_windows() {
    local ssh
    ssh=$(free_port 2222) || return 1
    echo "$ssh" > "$SRV/windows.ssh"
    if ! windows_qemu "$WIN_DIR/base.qcow2" "$1" "$ssh" -snapshot -daemonize -pidfile "$SRV/windows-$1.pid" > "$SRV/windows.log" 2>&1; then
        port_busy "$ssh" && return 75
        return 1
    fi
    PID=$(cat "$SRV/windows-$1.pid")
}
server_windows() { # Windows Server VM, booted from a throwaway snapshot of the built image
    need windows || exit 1
    start_server windows 3430 launch_windows
    export WIN_DIR
    source "$SCRIPT_DIR/helpers.sh"
    local i
    for ((i = 0; i < 120; i++)); do win_ps hostname > /dev/null 2>&1 && break; sleep 1; done
    [ $i -lt 120 ] || die "Windows didn't come up, see $SRV/windows.log"
    # An RDP connection this early breaks the next logon, so read the certificate over SSH.
    local pem=$SRV/rdp-trust/freerdp/server/127.0.0.1_$PORT.pem
    mkdir -p "${pem%/*}"
    for ((i = 0; i < 30; i++)); do
        win_ps "\$c = Get-ChildItem 'Cert:\\LocalMachine\\Remote Desktop' | Select-Object -First 1
            '-----BEGIN CERTIFICATE-----'; [Convert]::ToBase64String(\$c.RawData, 'InsertLineBreaks'); '-----END CERTIFICATE-----'" > "$pem"
        openssl x509 -in "$pem" -noout 2> /dev/null && break
        sleep 1
    done
    [ $i -lt 30 ] || die "can't read the Windows RDP certificate"
    echo "rdp://tester@127.0.0.1:$PORT   password: $WIN_PASSWORD   guest: win_ps, win_session"
}

# guest_qemu <disk> <spice-port> <ssh-port> [qemu args]: the Linux SPICE guest. Like a virt-manager VM:
# QXL, the agent channel, webdav for shared folders, and sound with a microphone. Only SSH reaches it.
guest_qemu() {
    local disk=$1 spice=$2 ssh=$3
    shift 3
    qemu-system-x86_64 -name krdc-test-spice-guest -enable-kvm -machine q35 -cpu host -smp 2 -m 1536 \
        -drive file="$disk",if=none,id=disk,discard=unmap -device virtio-blk-pci,drive=disk,bootindex=0 \
        -netdev user,id=net,restrict=${GUEST_RESTRICT:-on},hostfwd=tcp:127.0.0.1:$ssh-:22 -device virtio-net-pci,netdev=net \
        -device qxl-vga -spice port="$spice",addr=127.0.0.1,disable-ticketing=on \
        -device virtio-serial-pci \
        -chardev spicevmc,id=vdagent,name=vdagent -device virtserialport,chardev=vdagent,name=com.redhat.spice.0 \
        -chardev spiceport,id=webdav,name=org.spice-space.webdav.0 -device virtserialport,chardev=webdav,name=org.spice-space.webdav.0 \
        -audiodev spice,id=snd -device intel-hda -device hda-duplex,audiodev=snd \
        -display none "$@"
}

spice_guest_build() { # download Debian's cloud image and set it up with cloud-init (scripts/spice-guest)
    local disk=$GUEST_DIR/building.qcow2 seed=$GUEST_DIR/seed pid i
    need spice-guest-build || exit 1
    mkdir -p "$GUEST_DIR"
    exec 9> "$GUEST_DIR/build.lock"
    flock -n 9 || die "another spice-guest-build is running"
    [ -e "$GUEST_DIR/base.qcow2" ] && die "$GUEST_DIR/base.qcow2 exists; delete it to rebuild"
    local image=$GUEST_DIR/${GUEST_IMAGE##*/}
    if [ ! -f "$image" ]; then
        echo "krdc-test: downloading $GUEST_IMAGE"
        curl -fL --retry 3 --progress-bar -o "$image.part" "$GUEST_IMAGE" || die "download failed"
        local sum
        sum=$(curl -fsS "${GUEST_IMAGE%/*}/SHA512SUMS" | awk -v f="${image##*/}" '$2 == f { print $1 }')
        [ -n "$sum" ] && [ "$(sha512sum < "$image.part" | cut -d' ' -f1)" = "$sum" ] || { rm -f "$image.part"; die "checksum mismatch"; }
        mv "$image.part" "$image"
    fi
    [ -f "$GUEST_DIR/id_ed25519" ] || ssh-keygen -q -t ed25519 -N '' -C krdc-test-spice-guest -f "$GUEST_DIR/id_ed25519"
    qemu-img create -q -f qcow2 -F qcow2 -b "$image" "$disk" 6G || die "can't create $disk"
    # NoCloud seed: a directory qemu shows the guest as a FAT disk labelled cidata.
    rm -rf "$seed"
    mkdir -p "$seed"
    cp "$SCRIPT_DIR/spice-guest/meta-data" "$seed/"
    sed "s#@SSH_KEY@#$(cat "$GUEST_DIR/id_ed25519.pub")#" "$SCRIPT_DIR/spice-guest/user-data" > "$seed/user-data"
    echo "krdc-test: setting up the guest; the VM powers off when it's done (a few minutes)"
    GUEST_RESTRICT=off guest_qemu "$disk" "$(free_port 5990)" "$(free_port 2240)" \
        -drive driver=vvfat,dir="$seed",label=cidata,read-only=on,if=none,id=seed -device virtio-blk-pci,drive=seed \
        -serial file:"$GUEST_DIR/build.log" > "$GUEST_DIR/qemu.log" 2>&1 &
    pid=$!
    for ((i = 0; i < 1200; i++)); do kill -0 $pid 2> /dev/null || break; sleep 1; done
    kill $pid 2> /dev/null && die "setup didn't finish in 20 minutes; see $GUEST_DIR/build.log"
    grep -q 'krdc-setup done' "$GUEST_DIR/build.log" || die "setup failed; see $GUEST_DIR/build.log and $GUEST_DIR/qemu.log"
    # A standalone, compressed image: a few hundred MB instead of the image plus an overlay.
    qemu-img convert -c -O qcow2 "$disk" "$GUEST_DIR/base.qcow2" || die "can't convert $disk"
    rm -rf "$disk" "$seed" "$image"
    chmod a-w "$GUEST_DIR/base.qcow2"
    echo "krdc-test: SPICE guest ready in $GUEST_DIR ($(du -h "$GUEST_DIR/base.qcow2" | cut -f1))"
}

launch_spice_guest() {
    local ssh
    ssh=$(free_port 2240) || return 1
    echo "$ssh" > "$SRV/spice-guest.ssh"
    if ! guest_qemu "$GUEST_DIR/base.qcow2" "$1" "$ssh" -snapshot \
        -trace 'input_event_key_qcode',file="$SRV/spice-input.log" -trace 'input_event_btn',file="$SRV/spice-input.log" \
        -serial file:"$SRV/spice-guest-console.log" -daemonize -pidfile "$SRV/spice-guest-$1.pid" > "$SRV/spice-guest.log" 2>&1; then
        port_busy "$ssh" && return 75
        return 1
    fi
    PID=$(cat "$SRV/spice-guest-$1.pid")
}
server_spice_guest() { # Debian guest with the SPICE agent, booted from a throwaway snapshot of the built image
    need spice-guest || exit 1
    start_server spice-guest 5981 launch_spice_guest
    export GUEST_DIR
    source "$SCRIPT_DIR/helpers.sh"
    poll 120 spice_guest 'pgrep -u tester -x spice-vdagent' > /dev/null || die "the guest's X session didn't come up, see $SRV/spice-guest-console.log"
    echo "spice://127.0.0.1:$PORT   guest: spice_guest <command>"
}

launch_listen() {
    python3 -I -c '
import socket, sys
s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", int(sys.argv[1]))); s.listen(5)
while True:
    c, a = s.accept(); print("connection", a, c.recv(16), flush=True); c.close()
' "$1" >> "$SRV/listen.log" 2>&1 &
    PID=$!
}
server_listen() { # [port]: plain TCP listener, proves a URL reached the right plugin and port
    need listen || exit 1
    : > "$SRV/listen.log"
    if [ -n "${1:-}" ]; then
        port_busy "$1" && die "port $1 is in use"
        launch_listen "$1"
        remember_pid "$PID" listen
        sleep 0.5
        listener_is "$1" "$PID" || die "listener failed, see $SRV/listen.log"
        PORT=$1
    else
        start_server listen 5961 launch_listen
    fi
    echo "port $PORT   log: $SRV/listen.log"
}

stop_servers() {
    local pid name rt i
    stop_clips
    [ -f "$SRV/pids" ] || return 0
    while read -r pid name; do kill -- "$pid" 2> /dev/null; done < "$SRV/pids"
    if [ -f "$SRV/krdp-runtime" ]; then
        rt=$(cat "$SRV/krdp-runtime")
        # Session services (gvfsd, portals) recreate files there until they exit.
        pid=$(awk '$2 == "krdp" { print $1 }' "$SRV/pids")
        for ((i = 0; i < 50; i++)); do kill -0 -- "$pid" 2> /dev/null || break; sleep 0.1; done
        kill -9 -- "$pid" 2> /dev/null
        fusermount3 -u "$rt/doc" 2> /dev/null
        fusermount3 -u "$rt/gvfs" 2> /dev/null
        rm -rf "$rt" "$SRV/krdp-runtime"
    fi
    rm -f "$SRV/pids" "$SRV"/*.port
}

# `clip set` daemons outlive the run that started them; kill this directory's.
stop_clips() {
    local p
    for p in /proc/[0-9]*; do
        [ "$(readlink "$p/exe" 2> /dev/null)" = "$SRV/clip" ] && kill "${p#/proc/}" 2> /dev/null
    done
}

# A run still going in this directory (hung, or started in the background) and everything under it.
stop_run() {
    local pid i
    flock -n "$DIR/run.lock" true 2> /dev/null && return 0
    pid=$(cat "$DIR/run.pid" 2> /dev/null) || return 0
    kill "$pid" 2> /dev/null # timeout passes it on to the whole run
    for ((i = 0; i < 50; i++)); do kill -0 "$pid" 2> /dev/null || return 0; sleep 0.1; done
    echo "krdc-test: the run in $DIR didn't stop" >&2
}

# ---- Running KRDC ----

build_tool() { # name protocol.xml pkg-config-modules: build scripts/<name>.c into $SRV when it changes
    local name=$1 xml=$2 base bin=$SRV/$1
    base=$(basename "$xml" .xml)
    [ -x "$bin" ] && [ "$bin" -nt "$SCRIPT_DIR/$name.c" ] && return
    wayland-scanner client-header "$xml" "$SRV/$base-client-protocol.h" &&
        wayland-scanner private-code "$xml" "$SRV/$base-protocol.c" &&
        cc -O1 -I"$SRV" -o "$bin" "$SCRIPT_DIR/$name.c" "$SRV/$base-protocol.c" $(pkg-config --cflags --libs $3) ||
        die "$name build failed"
}

# run_x command...: run it on a private X server: Xvfb, or Xorg's dummy driver for several
# monitors side by side, since Xvfb can't do RandR monitors.
run_x() {
    local n=${KRDC_SCREENS:-1} size=${KRDC_SCREEN:-1280x900} xpid d rc i
    local w=${size%x*} h=${size#*x}
    rm -f "$DIR/x-display"
    if [ "$n" -gt 1 ]; then
        printf '%s\n' 'Section "ServerFlags"' '    Option "AutoAddGPU" "false"' '    Option "AutoAddDevices" "false"' 'EndSection' \
            'Section "Device"' '    Identifier "dummy"' '    Driver "dummy"' '    VideoRam 512000' 'EndSection' \
            'Section "Screen"' '    Identifier "screen"' '    Device "dummy"' '    DefaultDepth 24' '    SubSection "Display"' \
            '        Depth 24' "        Virtual $((w * n)) $h" '    EndSubSection' 'EndSection' > "$DIR/xorg.conf"
        Xorg -displayfd 9 -config "$DIR/xorg.conf" -noreset -nolisten tcp -logfile "$DIR/xorg.log" \
            9> "$DIR/x-display" > /dev/null 2>&1 3>&- &
    else
        # shellcheck disable=SC2086
        Xvfb -displayfd 9 -screen 0 "${size}x24" $XVFB_CRTCS -noreset -nolisten tcp 9> "$DIR/x-display" > "$DIR/xvfb.log" 2>&1 3>&- &
    fi
    xpid=$!
    d=$(wait_display "$DIR/x-display") || { kill $xpid; echo "X server didn't start" >&2; return 1; }
    if [ "$n" -gt 1 ]; then
        DISPLAY=$d xrandr --fb "$((w * n))x$h"
        DISPLAY=$d xrandr --setmonitor M0 "$w/340x$h/240+0+0" DUMMY0
        for ((i = 1; i < n; i++)); do DISPLAY=$d xrandr --setmonitor "M$i" "$w/340x$h/240+$((w * i))+0" none; done
    fi
    DISPLAY=$d "$@"
    rc=$?
    kill $xpid
    wait $xpid 2> /dev/null
    return $rc
}

run_krdc() { # url steps
    local url=$1 steps=$2 rc rt
    [ -f "$steps" ] || die "steps file '$steps' not found"
    steps=$(realpath "$steps")
    case ${KRDC_WAYLAND:-} in
    kwin) need wayland ;;
    weston) need weston ;;
    '') if [ "${KRDC_SCREENS:-1}" -gt 1 ]; then need x11-screens; else need x11; fi ;;
    *) die "KRDC_WAYLAND must be kwin or weston" ;;
    esac || exit 1
    # One run per KRDC_TEST_DIR: a second would overwrite this one's config, logs and shots.
    exec 8> "$DIR/run.lock"
    flock -n 8 || die "another run is using $DIR; give each agent its own KRDC_TEST_DIR"
    setup_env "$url"
    build_tool clip /usr/share/wayland-protocols/staging/ext-data-control/ext-data-control-v1.xml "wayland-client x11"
    build_tool wl-input /usr/share/plasma-wayland-protocols/fake-input.xml "wayland-client xkbcommon"
    rm -f "$DIR"/shots/*.png "$DIR/compositor.log"
    # Each run starts with empty event logs (servers append, so truncating is safe).
    for f in "$SRV/rdp-input.log" "$SRV/vnc-log.log" "$SRV/spice-input.log" "$SRV/qemu-vnc-input.log"; do [ -f "$f" ] && : > "$f"; done
    eval "$(print_env)"
    export KRDC_BIN=$BUILD/bin/krdc KRDC_URL=$url KRDC_HELPERS=$SCRIPT_DIR/helpers.sh
    export CLIP=$SRV/clip WL_INPUT=$SRV/wl-input WIN_DIR GUEST_DIR
    # The trap also stops KRDC and the compositor when a steps file calls exit.
    local body='exec 2>&3; source "$KRDC_HELPERS"; trap stop_krdc EXIT; start_audio; start_krdc; source "$0"'
    # Private runtime dir: own audio server and portals, and Wayland socket paths must fit in 108
    # bytes, which a deep KRDC_TEST_DIR would not.
    rt=$(mktemp -d "${TMPDIR:-/tmp}/krdcrt.XXXX")
    (
        export XDG_RUNTIME_DIR=$rt
        # dbus/portal chatter goes to session.log; the steps keep the real stderr (fd 3).
        if [ -n "${KRDC_WAYLAND:-}" ]; then
            unset DISPLAY
            timeout "${KRDC_TIMEOUT:-90}" dbus-run-session -- bash -c "source \"\$KRDC_HELPERS\"; start_compositor || exit 1; $body" "$steps" \
                3>&2 2> "$DIR/session.log" &
        else
            if [ -n "${KRDC_SCALE:-}" ]; then
                local scales factors i
                IFS=, read -ra scales <<< "$KRDC_SCALE"
                factors=${scales[0]}
                for ((i = 1; i < ${KRDC_SCREENS:-1}; i++)); do factors+=";${scales[i]:-${scales[-1]}}"; done
                export QT_SCREEN_SCALE_FACTORS=$factors
            fi
            export DIR XVFB_CRTCS
            XVFB_CRTCS=$(xvfb_crtcs)
            timeout "${KRDC_TIMEOUT:-90}" bash -c "$(declare -f run_x wait_display); run_x dbus-run-session -- bash -c \"\$1\" \"\$2\"" _ "$body" "$steps" \
                3>&2 2> "$DIR/session.log" &
        fi
        # For `stop`: timeout runs the whole run in its own process group and passes signals on.
        echo $! > "$DIR/run.pid"
        wait $!
    ) 8>&-
    rc=$?
    rm -f "$DIR/run.pid"
    exec 8>&-
    # The document portal's FUSE mount can outlive the session by a moment.
    fusermount3 -u "$rt/doc" 2> /dev/null
    rm -rf "$rt"
    echo "krdc-test: steps exit $rc; log $DIR/krdc.log; shots $DIR/shots/"
    return $rc
}

# ---- Smoke tests ----

smoke_wayland() { # full screen session (starts shortcut inhibition), then input, on kwin
    printf '%s\n' 'source "$(dirname "$KRDC_HELPERS")/../examples/connect.sh" || exit 1' \
        'sleep 3; kill -0 $KRDC_PID 2>/dev/null || { echo "krdc died in full screen" >&2; exit 1; }' > "$DIR/wayland-steps.sh"
    KRDC_WAYLAND=kwin KRDC_ARGS=--fullscreen run_krdc test://host "$DIR/wayland-steps.sh" || return 1
    echo "krdc-test: wayland full screen passed"
    KRDC_WAYLAND=kwin smoke vnc
}

smoke_url() { # server script: start the server, run examples/<script> against it, stop it
    local url rc
    url=$("server_$1" | cut -d' ' -f1)
    [ -n "$url" ] || { stop_servers; die "$1 server failed to start"; }
    run_krdc "$url" "$SCRIPT_DIR/../examples/$2"
    rc=$?
    stop_servers
    [ $rc -eq 0 ] && echo "krdc-test: $1 smoke test passed"
    return $rc
}

smoke() { # proto: start its server, run examples/input.sh, check what arrived
    local proto=$1 url expect rc got
    stop_servers
    case $proto in
    test) run_krdc test://host "$SCRIPT_DIR/../examples/connect.sh" && echo "krdc-test: test smoke test passed"; return ;;
    vnc) url=$(server_vnc_log | cut -d' ' -f1) && expect=$'0x68\n0x69\n0xffe3\n0x77' ;;
    rdp) url=$(server_rdp | cut -d' ' -f1) && expect=$'h\ni\nControl_L\nw' ;;
    spice)
        url=$(server_spice)
        rc=$?
        if [ $rc = 2 ]; then
            echo "krdc-test: no SPICE server; only checking that KRDC reaches the port" >&2
            url=spice://127.0.0.1:$(server_listen | cut -d' ' -f2) || return 1
            printf 'sleep 5\n' > "$DIR/spice-steps.sh"
            run_krdc "$url" "$DIR/spice-steps.sh"
            stop_servers
            grep -q connection "$SRV/listen.log" && echo "krdc-test: SPICE client connected to the port" && return 0
            echo "krdc-test: KRDC never connected to the port" >&2
            return 1
        fi
        expect=$'h\ni\nctrl\nw' ;;
    wayland) smoke_wayland; return ;;
    krdp) smoke_url krdp resize-clipboard.sh; return ;;
    windows) KRDC_PASSWORD=$WIN_PASSWORD KRDC_TIMEOUT=${KRDC_TIMEOUT:-240} smoke_url windows windows.sh; return ;;
    spice-guest) smoke_url spice_guest spice-guest.sh; return ;;
    *) die "smoke test|vnc|rdp|spice|spice-guest|krdp|windows|wayland" ;;
    esac
    [ -n "$url" ] || { stop_servers; die "$proto server failed to start"; }
    run_krdc "$url" "$SCRIPT_DIR/../examples/input.sh"
    rc=$?
    source "$SCRIPT_DIR/helpers.sh"
    got=$("${proto}_events" | awk '$1 == "key" && $2 == "down" { print $3 }')
    stop_servers
    if [ "$got" != "$expect" ]; then
        echo "krdc-test: expected key presses:" $expect "got:" $got >&2
        [ "$got" = "${expect%$'\n'*}" ] && echo "krdc-test: everything but Ctrl+W arrived. Before 'Send shortcuts to the" \
            "remote session' (27.04), KRDC closes the tab on Ctrl+W, so release branches fail this step." >&2
        return 1
    fi
    [ $rc = 0 ] && echo "krdc-test: $proto smoke test passed"
    return $rc
}

case ${1:-} in
check | windows-build | spice-guest-build | port) ;;
smoke | server | run | stop | events | env) init_state ;;
*) awk 'NR > 1 && /^#/ { sub(/^# ?/, ""); print; next } NR > 1 { exit }' "$0"; exit 1 ;;
esac

case $1 in
check) shift; check "$@" ;;
smoke) smoke "${2:-}" ;;
server)
    shift
    case ${1:-} in
    vnc) server_vnc ;;
    vnc-log) shift; server_vnc_log "$@" ;;
    rdp) server_rdp ;;
    krdp) server_krdp ;;
    windows) server_windows ;;
    spice) server_spice ;;
    spice-guest) server_spice_guest ;;
    listen) server_listen "${2:-}" ;;
    *) die "server vnc|vnc-log|rdp|krdp|windows|spice|spice-guest|listen [port]" ;;
    esac
    ;;
windows-build) windows_build "${2:-}" ;;
spice-guest-build) spice_guest_build ;;
run)
    [ $# -eq 3 ] || die "run <url|-> <steps.sh>"
    [ -n "$2" ] || die "run: empty URL; did the server start?"
    run_krdc "$2" "$3"
    ;;
stop) stop_run; stop_servers ;;
events)
    source "$SCRIPT_DIR/helpers.sh"
    case ${2:-} in
    rdp) rdp_events ;; vnc) vnc_events ;; qemu-vnc) qemu_vnc_events ;; spice) spice_events ;; windows) windows_events ;;
    *) die "events rdp|vnc|qemu-vnc|spice|windows" ;;
    esac
    ;;
port) [[ ${2:-} =~ ^[0-9]+$ ]] || die "port <base>"; free_port "$2" ;;
env) setup_env; print_env ;;
esac
