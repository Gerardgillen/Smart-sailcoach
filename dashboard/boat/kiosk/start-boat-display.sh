#!/bin/sh
# Opens the boat display full-screen on the Pi Touch Display.
# Started automatically by ~/.config/labwc/autostart (see install.sh).
# Each start is logged to ~/.cache/boat-display.log so a failed boot can be checked.

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PAGE_FILE="$SCRIPT_DIR/../display/index.html"
LOG="$HOME/.cache/boat-display.log"

mkdir -p "$HOME/.cache"
# Keep the log small: start again once it passes about 100 KB
[ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 100000 ] && : > "$LOG"
log() { echo "$(date '+%F %T') $*" >> "$LOG"; }

log "start: dir=$SCRIPT_DIR WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-unset}"

if [ ! -f "$PAGE_FILE" ]; then
  log "ERROR: $PAGE_FILE not found"
  sleep 30   # stop lwrespawn restarting this in a tight loop
  exit 1
fi

# Chromium is called "chromium" on newer Raspberry Pi OS, "chromium-browser" on older
BROWSER=$(command -v chromium || command -v chromium-browser)
if [ -z "$BROWSER" ]; then
  log "ERROR: Chromium not installed (sudo apt install chromium)"
  sleep 30
  exit 1
fi

log "opening $BROWSER"
exec "$BROWSER" \
  --kiosk \
  --noerrdialogs \
  --disable-infobars \
  --no-first-run \
  --disable-session-crashed-bubble \
  --disable-pinch \
  --overscroll-history-navigation=0 \
  --password-store=basic \
  --allow-file-access-from-files \
  --ozone-platform=wayland \
  "file://$PAGE_FILE" >> "$LOG" 2>&1
