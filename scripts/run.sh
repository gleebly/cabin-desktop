#!/usr/bin/env bash
# Starts Cabin nested in the current desktop. The private D-Bus session stops
# single-instance apps from opening their window on the host instead of the TV.
set -eu
cd "$(dirname "$0")/.."
make -s
export CABIN_PRIVATE_BUS=1
exec dbus-run-session -- build/cabin "$@"
