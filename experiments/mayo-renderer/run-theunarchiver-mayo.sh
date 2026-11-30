#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
#
# Runs The Unarchiver against the native Mayonnaise AppKit host.
# DevMateKit imports several XPC, Security and CAConstraint symbols that the
# compatibility layer does not provide yet; zero stubs are enough for the
# archive window and do not affect the ported UI path.
#
#   experiments/mayo-renderer/run-theunarchiver-mayo.sh [APP_OR_DMG] [arguments...]

set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
stage=${REEF_STAGE:-$root/runtime/reef-stage}
toolkit=${REEF_TOOLKIT_LIB:-$root/runtime/toolkit/usr/lib/x86_64-linux-gnu}
extract=${REEF_DMG_DIR:-$root/runtime/theunarchiver-dmg}
artifacts=${REEF_ARTIFACTS_DIR:-$root/artifacts}
mkdir -p "$artifacts"

if [ $# -gt 0 ]; then
    app=$1
    shift
elif [ -d "$extract/The Unarchiver/The Unarchiver.app" ]; then
    app="$extract/The Unarchiver/The Unarchiver.app"
else
    app="$HOME/Downloads/TheUnarchiver.dmg"
fi

case $app in
    *.dmg)
        if [ ! -d "$extract/The Unarchiver/The Unarchiver.app" ]; then
            echo "extracting $app to $extract" >&2
            mkdir -p "$extract"
            7z x -y -o"$extract" "$app" >/dev/null
        fi
        app="$extract/The Unarchiver/The Unarchiver.app"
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

REEF_NO_FULLSCREEN=1
export REEF_NO_FULLSCREEN
export REEF_ARTIFACTS_DIR="$artifacts"
export LD_LIBRARY_PATH="$toolkit${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$stage/usr/bin/reef" --stub-missing=zero "$app" "$@"
