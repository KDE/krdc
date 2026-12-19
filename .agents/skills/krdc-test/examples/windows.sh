# Windows VM: keys typed in KRDC reach tester's session, then resize and clipboard.
source "$(dirname "${BASH_SOURCE[0]}")/connect.sh" || exit 1
echo "waiting for tester's desktop" >&2
poll 90 windows_session_ready || { echo "tester's desktop never started" >&2; exit 1; }
windows_keylog_start || exit 1
focus_view
type_text hi
key ctrl
# The key logger polls, so give it a moment.
keys_arrived() { got=$(windows_events | awk '$2 == "down" { print $3 }' | tr '\n' ' '); [ "$got" = "H I Control " ]; }
poll 10 keys_arrived || { echo "expected key presses: H I Control, got: $got" >&2; exit 1; }
echo "keys reached Windows: $got" >&2
source "$(dirname "${BASH_SOURCE[0]}")/resize-clipboard.sh"
