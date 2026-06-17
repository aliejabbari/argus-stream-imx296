#!/bin/bash
# Live preview on the Jetson's LOCAL monitor (run this from the Jetson desktop, not over SSH).
#   ./run_view.sh            -> Python app
#   ./run_view.sh cpp        -> C++ app
# Any extra args pass through, e.g.:  ./run_view.sh --argus 'gainrange="1 8"'
HERE="$(cd "$(dirname "$0")" && pwd)"
export DISPLAY="${DISPLAY:-:0}"
xhost +si:localuser:"$(whoami)" >/dev/null 2>&1 || true
if [ "$1" = "cpp" ]; then shift; exec "$HERE/imx296_view" "$@"; fi
exec python3 "$HERE/imx296_view.py" "$@"
