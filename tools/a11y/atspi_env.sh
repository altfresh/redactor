#!/bin/bash
# Bring up a headless AT-SPI environment; print exports for a client to source.
export DISPLAY=:99
pgrep -f "Xvfb :99" >/dev/null || (Xvfb :99 -screen 0 1280x800x24 >/tmp/xvfb.log 2>&1 &)
sleep 1
# session bus
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ]; then
  eval "$(dbus-launch --sh-syntax)"
fi
export GTK_A11Y=none
# at-spi bus launcher provides the a11y bus on the session bus; start it + registry
pgrep -f at-spi-bus-launcher >/dev/null || (/usr/libexec/at-spi-bus-launcher --launch-immediately >/tmp/atspi-bus.log 2>&1 &)
sleep 1
pgrep -f at-spi2-registryd >/dev/null || (/usr/libexec/at-spi2-registryd >/tmp/atspi-reg.log 2>&1 &)
sleep 1
echo "export DISPLAY=$DISPLAY"
echo "export DBUS_SESSION_BUS_ADDRESS='$DBUS_SESSION_BUS_ADDRESS'"
