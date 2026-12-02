#!/bin/bash
# Shows why the boat display did not come up. Run on the Pi (works over SSH):
#   bash <boat-display folder>/kiosk/check.sh
SRC="$(cd "$(dirname "$0")/.." && pwd)"
ok()  { echo "  OK    $*"; }
bad() { echo "  PROBLEM  $*"; }

echo "Boat display folder: $SRC"

echo "Desktop session:"
if pgrep -x labwc >/dev/null; then ok "labwc is running"
elif pgrep -x wayfire >/dev/null; then bad "wayfire is running, not labwc (raspi-config -> Advanced Options -> Wayland -> labwc)"
elif pgrep -x Xorg >/dev/null; then bad "X11 is running, not labwc (raspi-config -> Advanced Options -> Wayland -> labwc)"
else bad "no desktop running (Pi booted to the console or the login screen)"; fi
if grep -q '^autologin-user=' /etc/lightdm/lightdm.conf 2>/dev/null; then
  ok "desktop auto-login is on ($(grep '^autologin-user=' /etc/lightdm/lightdm.conf | cut -d= -f2))"
else
  bad "desktop auto-login is off: sudo raspi-config nonint do_boot_behaviour B4"
fi

echo "Autostart (~/.config/labwc/autostart):"
LINE="$(grep start-boat-display.sh "$HOME/.config/labwc/autostart" 2>/dev/null)"
if [ -z "$LINE" ]; then bad "no kiosk line: run bash $SRC/kiosk/install.sh"
else
  echo "        $LINE"
  case "$LINE" in \#*) bad "line is commented out";; esac
  [ "$(echo "$LINE" | grep -c start-boat-display.sh)" -gt 1 ] && bad "more than one kiosk line"
  TARGET="$(echo "$LINE" | grep -o '/[^" ]*start-boat-display\.sh' | head -1)"
  if [ -f "$TARGET" ]; then ok "script exists: $TARGET"; else bad "script not found: $TARGET"; fi
fi

echo "Launcher script:"
S="$SRC/kiosk/start-boat-display.sh"
[ -x "$S" ] && ok "executable" || bad "not executable: chmod +x $S"
grep -q $'\r' "$S" && bad "Windows line endings: sed -i 's/\r\$//' $S" || ok "line endings"
[ -f "$SRC/display/index.html" ] && ok "display/index.html found" || bad "display/index.html missing"
[ -x /usr/bin/lwrespawn ] && ok "lwrespawn installed" || bad "/usr/bin/lwrespawn missing"
B="$(command -v chromium || command -v chromium-browser)"
[ -n "$B" ] && ok "browser: $B" || bad "Chromium not installed"

echo "Running now:"
pgrep -af 'lwrespawn|start-boat-display' | grep -v check.sh | sed 's/^/        /' || true
echo "        chromium processes: $(pgrep -c chromium)"

echo "Last lines of ~/.cache/boat-display.log:"
if [ -f "$HOME/.cache/boat-display.log" ]; then
  tail -n 15 "$HOME/.cache/boat-display.log" | sed 's/^/        /'
else
  echo "        (no log: the launcher has not run since this version was installed)"
fi
