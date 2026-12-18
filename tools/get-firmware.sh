#!/bin/sh
# Backward-compatible wrapper: the installer now lives at ./install.sh.
exec "$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)/install.sh" "$@"
