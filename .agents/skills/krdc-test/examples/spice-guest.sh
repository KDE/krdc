# SPICE guest: keys reach the guest, its desktop follows the window, clipboard both ways, and its sound plays here.
source "$(dirname "${BASH_SOURCE[0]}")/connect.sh" || exit 1
focus_view
type_text hi
keys_arrived() { got=$(spice_events | awk '$2 == "down" { print $3 }' | tr '\n' ' '); [ "$got" = "h i " ]; }
poll 5 keys_arrived || { echo "expected key presses: h i, got: $got" >&2; exit 1; }
echo "keys reached the guest: $got" >&2
source "$(dirname "${BASH_SOURCE[0]}")/resize-clipboard.sh"
spice_guest -n 'speaker-test -c 2 -t sine -l 3'
playing() { audio_streams | grep -qx playback; }
poll 10 playing || { echo "the guest's sound never reached this computer" >&2; exit 1; }
echo "guest sound plays here" >&2
