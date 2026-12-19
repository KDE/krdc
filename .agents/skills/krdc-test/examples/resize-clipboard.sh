# Connect, resize the window and check that the remote desktop follows, then copy text both ways.
# Needs a server with display control and clipboard (`server krdp` or `server windows`).
[ -n "${CONNECTED:-}" ] || source "$(dirname "${BASH_SOURCE[0]}")/connect.sh" || exit 1

before=$(remote_size)
resize 1100 800
size_changed() { [ "$(remote_size)" != "$before" ]; }
poll 10 size_changed || { echo "remote desktop stayed $before after resizing the window" >&2; exit 1; }
echo "remote desktop: $before -> $(remote_size)" >&2
shot_window resized

focus_view
clip_set "from-krdc-$$"
remote_has() { [ "$(remote_clip_get)" = "$1" ]; }
poll 10 remote_has "from-krdc-$$" || { echo "local clipboard didn't reach the server: '$(remote_clip_get)'" >&2; exit 1; }
# Like a user switching back to KRDC: on Wayland it needs input newer than the local copy to set the clipboard.
focus_view
remote_clip_set "from-server-$$"
local_has() { [ "$(clip_get)" = "$1" ]; }
poll 10 local_has "from-server-$$" || { echo "server clipboard didn't reach KRDC's side: '$(clip_get)'" >&2; exit 1; }
echo "clipboard copied both ways" >&2
