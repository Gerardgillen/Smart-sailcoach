#!/bin/bash
# One-time setup on the boat Pi. Run from inside the boat-display folder:
#   bash kiosk/install.sh
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$HOME/boat-display"

# 1. Copy the display files to ~/boat-display
if [ "$SRC" != "$DEST" ]; then
  mkdir -p "$DEST"
  cp -r "$SRC/display" "$SRC/kiosk" "$DEST/"
fi
chmod +x "$DEST/kiosk/start-boat-display.sh"

# 2. Start the display when the desktop loads (labwc = Raspberry Pi OS desktop)
mkdir -p "$HOME/.config/labwc"
AUTO="$HOME/.config/labwc/autostart"
touch "$AUTO"
if ! grep -q "start-boat-display.sh" "$AUTO"; then
  # lwrespawn restarts the browser if it ever closes or crashes.
  # The short sleep avoids a white screen when Chromium starts too early.
  echo "sleep 5 && /usr/bin/lwrespawn $DEST/kiosk/start-boat-display.sh &" >> "$AUTO"
fi

# 3. Stop the screen going blank during a race
if command -v raspi-config >/dev/null; then
  sudo raspi-config nonint do_blanking 1 || true
fi

echo "Done. Reboot with: sudo reboot"
echo "To turn the kiosk off: delete the start-boat-display line in ~/.config/labwc/autostart and reboot"
echo "(closing Chromium will not work - lwrespawn opens it again straight away)"
