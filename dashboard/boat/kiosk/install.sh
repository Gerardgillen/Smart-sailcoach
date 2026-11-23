#!/bin/bash
# One-time setup on the boat Pi. Run from inside the boat-display folder:
#   bash kiosk/install.sh
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
START="$SRC/kiosk/start-boat-display.sh"

# Run the dashboard directly from this checkout. Do not create or start a copy.
chmod +x "$START"

# 2. Start the display when the desktop loads (labwc = Raspberry Pi OS desktop)
mkdir -p "$HOME/.config/labwc"
AUTO="$HOME/.config/labwc/autostart"
touch "$AUTO"
tmp="$(mktemp)"
grep -v "start-boat-display.sh" "$AUTO" > "$tmp" || true
mv "$tmp" "$AUTO"

# lwrespawn restarts the browser if it ever closes or crashes.
# The short sleep avoids a white screen when Chromium starts too early.
echo "sleep 5 && /usr/bin/lwrespawn $START &" >> "$AUTO"

# 3. Stop the screen going blank during a race
if command -v raspi-config >/dev/null; then
  sudo raspi-config nonint do_blanking 1 || true
fi

echo "Done. Reboot with: sudo reboot"
echo "To turn the kiosk off: delete the start-boat-display line in ~/.config/labwc/autostart and reboot"
echo "(closing Chromium will not work - lwrespawn opens it again straight away)"
