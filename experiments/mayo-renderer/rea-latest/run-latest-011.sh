#!/usr/bin/env bash
# Launch the fixed Latest 0.11 bundle through Reef with a visible GUI window.
set -euo pipefail

APP="${1:-/home/mango/Music/reef-src-main/runtime/latest011-fixed/Latest.app}"
export REEF_ARTIFACTS_DIR=/home/mango/Music/reef-src-main/artifacts
export LD_LIBRARY_PATH=/home/mango/Music/reef-src-main/runtime/toolkit/usr/lib/x86_64-linux-gnu
export CFFIXED_USER_HOME="${CFFIXED_USER_HOME:-/tmp/opencode/latest-final-home}"
mkdir -p "$CFFIXED_USER_HOME"

exec /home/mango/Music/reef-src-main/runtime/reef-stage/usr/bin/reef --stub-missing "$APP"
