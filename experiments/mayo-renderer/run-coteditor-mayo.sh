#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# Runs CotEditor against the native Mayonnaise AppKit host. This is the real
# port: Mayo windows, widgets, overlays, glyphs and app-drawn content, with no
# Canvas2D LD_PRELOAD shim. The old bridge script is kept only as history.
#
#   experiments/mayo-renderer/run-coteditor-mayo.sh [APP_OR_DMG] [arguments...]
#
# CotEditor restores its fullscreen document state at launch. Force a windowed
# first window by default; set REEF_ALLOW_FULLSCREEN=1 to keep the old behavior.

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
stage=${REEF_STAGE:-$root/runtime/reef-stage}
toolkit=${REEF_TOOLKIT_LIB:-$root/runtime/toolkit/usr/lib/x86_64-linux-gnu}
extract=${REEF_DMG_DIR:-$root/runtime/coteditor-dmg}
artifacts=${REEF_ARTIFACTS_DIR:-$root/artifacts}
mkdir -p "$artifacts"

if [ $# -gt 0 ]; then
    app=$1
    shift
elif [ -d "$extract/CotEditor.app" ]; then
    app="$extract/CotEditor.app"
else
    app="$HOME/Downloads/CotEditor_7.2.0.dmg"
fi

case $app in
    *.dmg)
        if [ ! -d "$extract/CotEditor.app" ]; then
            echo "extracting $app to $extract" >&2
            mkdir -p "$extract"
            7z x -y -o"$extract" "$app" >/dev/null
        fi
        app="$extract/CotEditor.app"
        ;;
esac

for required in "$stage/usr/bin/reef" "$stage/usr/lib/cutefish-reef/host/libreef-appkit-host.so"; do
    if [ ! -e "$required" ]; then
        echo "missing $required" >&2
        exit 1
    fi
done
if [ ! -d "$toolkit" ]; then
    echo "missing toolkit libraries at $toolkit (set REEF_TOOLKIT_LIB)" >&2
    exit 1
fi

# Only the startup restore is suppressed. Explicit fullscreen commands from
# the running app are still handled by the native host.
if [ "${REEF_ALLOW_FULLSCREEN:-0}" = "1" ]; then
    unset REEF_NO_FULLSCREEN
else
    REEF_NO_FULLSCREEN=1
    export REEF_NO_FULLSCREEN
fi

export REEF_ARTIFACTS_DIR="$artifacts"
export LD_LIBRARY_PATH="$toolkit${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$stage/usr/bin/reef" "$app" "$@"
