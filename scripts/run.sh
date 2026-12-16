#!/usr/bin/env bash
# Starts Cabin nested in the current desktop. The private D-Bus session stops
# single-instance apps from opening their window on the host instead of the TV.
set -eu
cd "$(dirname "$0")/.."
make -s
export CABIN_PRIVATE_BUS=1
unset CABIN_SESSION
# The scope collects services the private bus starts, so none outlive Cabin.
unit=cabin-nested-$$.scope
trap 'systemctl --user stop "$unit" 2>/dev/null || true' EXIT
systemd-run --user --scope --quiet --collect --unit="$unit" dbus-run-session -- build/cabin "$@"
