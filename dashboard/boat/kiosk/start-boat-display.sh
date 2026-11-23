#!/bin/sh
# Opens the boat display full-screen on the Pi Touch Display.
# Started automatically by ~/.config/labwc/autostart (see install.sh).

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PAGE="file://$SCRIPT_DIR/../display/index.html"

# Chromium is called "chromium" on newer Raspberry Pi OS, "chromium-browser" on older
BROWSER=$(command -v chromium || command -v chromium-browser)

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
  "$PAGE"
