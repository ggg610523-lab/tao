#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# Runs CotEditor through the staged reef root (rebuilt loader + AppKit host)
# and the published cutefish-toolkit. This is the working runtime path; it is
# independent of the Mayonnaise renderer core in this directory.
#
#   experiments/mayo-renderer/run-coteditor.sh [APP_OR_DMG] [arguments...]
#
# Override the prepared paths with REEF_STAGE, REEF_TOOLKIT_LIB and
# REEF_DMG_DIR. The default APP is the extracted 7.2.0 DMG from Downloads.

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

if [ ! -x "$stage/usr/bin/reef" ]; then
    echo "missing $stage/usr/bin/reef (set REEF_STAGE)" >&2
    exit 1
fi
if [ ! -e "$stage/usr/lib/cutefish-reef/host/libreef-appkit-host.so" ]; then
    echo "missing $stage/usr/lib/cutefish-reef/host/libreef-appkit-host.so" >&2
    exit 1
fi
if [ ! -d "$toolkit" ]; then
    echo "missing toolkit libraries at $toolkit (set REEF_TOOLKIT_LIB)" >&2
    exit 1
fi

export REEF_ARTIFACTS_DIR="$artifacts"
export LD_LIBRARY_PATH="$toolkit${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$stage/usr/bin/reef" "$app" "$@"
