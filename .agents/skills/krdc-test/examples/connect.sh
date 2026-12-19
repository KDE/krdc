# Connect, then screenshot the window. Works for every protocol.
if [[ $KRDC_URL == rdp://* ]]; then
    wait_log 'Authenticating' || exit 1
    login "${KRDC_PASSWORD:-secret}"
fi
wait_connected 30 || { shot failed; exit 1; }
sleep 2
shot_window connected
CONNECTED=1
