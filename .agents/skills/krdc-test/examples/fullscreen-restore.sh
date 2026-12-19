# Full screen on the second output, minimize and restore, then leave and re-enter full screen.
# The window must stay on that output (bug 530511). Use outputs with different scales:
#   krdc-test.sh server rdp
#   KRDC_WAYLAND=kwin KRDC_SCREENS=2 KRDC_SCALE=1.5,1.25 krdc-test.sh run <url> examples/fullscreen-restore.sh
if [[ $KRDC_URL == rdp://* ]]; then
    wait_log 'Authenticating' || exit 1
    login "${KRDC_PASSWORD:-secret}"
fi
wait_connected 30 || { shot failed; exit 1; }
X=$(kwin_js 'if (!w.transient) PRINT Math.round(workspace.screens[1].geometry.x));')
move_window $((X + 50)) 50
OUTPUT=$(window_state | sed 's/^output=\([^ ]*\).*/\1/')
echo "windowed: $(window_state)"
check() { # <step>: print the state, fail unless still full screen on $OUTPUT
    local state
    state=$(window_state)
    echo "$1: $state"
    shot "$1"
    [[ $state == "output=$OUTPUT fs=true min=false"* ]] || { echo "FAIL: $1 is not full screen on $OUTPUT"; exit 1; }
}
action switch_fullscreen; sleep 2; check fullscreen
action minimize_fullscreen; sleep 1
echo "minimized: $(window_state)"
restore_window; sleep 1; check restored
action switch_fullscreen; sleep 2; echo "left: $(window_state)"; shot left
action switch_fullscreen; sleep 2; check fullscreen-again
