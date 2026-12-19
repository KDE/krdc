# Connect, click into the view, type "hi" and press Ctrl+W.
# Afterwards `krdc-test.sh events rdp|vnc|spice` should list h, i, Control and w,
# and the tab must still be open (Ctrl+W went to the remote, not KRDC).
source "$(dirname "${BASH_SOURCE[0]}")/connect.sh" || exit 1
focus_view
type_text hi
key ctrl+w
sleep 1
still_connected || { echo "session closed after Ctrl+W" >&2; exit 1; }
shot_window after-input
