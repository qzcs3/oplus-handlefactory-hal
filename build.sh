#!/usr/bin/env bash
# Compatibility wrapper: the supported build is the standalone NDK 27 build.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "$HERE/standalone/build.sh" "$@"
