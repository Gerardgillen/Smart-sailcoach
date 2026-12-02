#!/bin/bash
# One-time setup on the boat Pi. Works from wherever the boat-display folder is, e.g.
#   bash ~/Boat_Display/boat-display/kiosk/install.sh
set -e
SRC="$(cd "$(dirname "$0")/.." && pwd)"
START="$SRC/kiosk/start-boat-display.sh"
echo "Boat display folder: $SRC"

# 1. Make the scripts runnable. Files copied from Windows (USB stick, scp from a PC)
#    can have Windows line endings and no execute bit; either one stops the kiosk at boot.
sed -i 's/\r$//' "$SRC"/kiosk/*.sh
chmod +x "$SRC"/kiosk/*.sh

if [ ! -x /usr/bin/lwrespawn ]; then
  echo "WARNING: /usr/bin/lwrespawn not found. Update Raspberry Pi OS (sudo apt update && sudo apt full-upgrade)."
fi

# 2. Start the display when the desktop loads (labwc = Raspberry Pi OS desktop)
mkdir -p "$HOME/.config/labwc"
AUTO="$HOME/.config/labwc/autostart"
touch "$AUTO"
tmp="$(mktemp)"
grep -v "start-boat-display.sh" "$AUTO" > "$tmp" || true
mv "$tmp" "$AUTO"

# lwrespawn restarts the browser if it ever closes or crashes.
# The short sleep avoids a white screen when Chromium starts too early.
echo "sleep 5 && /usr/bin/lwrespawn \"$START\" &" >> "$AUTO"

if command -v raspi-config >/dev/null; then
  # 3. The autostart file only runs when the desktop logs in by itself after boot.
  #    B4 = boot to desktop, logged in automatically.
  if ! grep -q '^autologin-user=' /etc/lightdm/lightdm.conf 2>/dev/null; then
    echo "Turning on desktop auto-login (needed for the kiosk to start at boot)"
    sudo raspi-config nonint do_boot_behaviour B4 || true
  fi

  # 4. Stop the screen going blank during a race
  sudo raspi-config nonint do_blanking 1 || true
fi

# The autostart file above is only read by labwc
if pgrep -x wayfire >/dev/null || pgrep -x Xorg >/dev/null; then
  echo "WARNING: the desktop is not running labwc, so the kiosk will not auto start."
  echo "         Switch it with: sudo raspi-config  -> Advanced Options -> Wayland -> labwc"
fi

echo "Done. Reboot with: sudo reboot"
echo "If the screen does not come up after the reboot, run: bash $SRC/kiosk/check.sh"
echo "To turn the kiosk off: delete the start-boat-display line in ~/.config/labwc/autostart and reboot"
echo "(closing Chromium will not work - lwrespawn opens it again straight away)"
