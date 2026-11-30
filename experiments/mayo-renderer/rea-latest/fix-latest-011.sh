#!/usr/bin/env bash
# Build a Reef-runnable copy of Latest 0.11 from the GitHub DMG extraction.
set -euo pipefail

SRC="${1:-/tmp/opencode/latest011/Latest.app}"
DST="${2:-/home/mango/Music/reef-src-main/runtime/latest011-fixed/Latest.app}"

if [[ ! -d "$SRC" ]]; then
  echo "source app not found: $SRC" >&2
  exit 1
fi

rm -rf "$DST"
mkdir -p "$(dirname "$DST")"
cp -a "$SRC" "$DST"

# Reef's AppKit reads storyboard .nib directories as files. Replace each
# Foo.nib directory with the legacy flat Foo.nib file it contains.
STORYBOARD="$DST/Contents/Resources/Base.lproj/Main.storyboardc"
for nib_dir in "$STORYBOARD"/*.nib; do
  [[ -d "$nib_dir" ]] || continue
  legacy="$nib_dir/keyedobjects.nib"
  if [[ ! -f "$legacy" ]]; then
    echo "missing $legacy" >&2
    exit 1
  fi
  flat="${nib_dir}.flat"
  cp "$legacy" "$flat"
  rm -rf "$nib_dir"
  mv "$flat" "$nib_dir"
done

# Make four nil outlet force-unwraps in -[MainWindowController
# updateCheckerDidFinishCheckingForUpdates:] nil-safe in the x86_64 slice.
# Each `je trap` becomes `jmp continuation`; objc_msgSend(nil, ...) is a no-op.
python3 - "$DST/Contents/MacOS/Latest" <<'PY'
import sys

path = sys.argv[1]
data = bytearray(open(path, 'rb').read())

# Fat x86_64 slice starts at 0x4000, so VM 0xb053 is file offset 0xf053.
patches = [
    (0xf053, 0xb059),
    (0xf08b, 0xb091),
    (0xf0c3, 0xb0c9),
    (0xf0fb, 0xb101),
]
for off, target in patches:
    vm = off - 0x4000
    if data[off:off + 2] != bytes.fromhex('0f84'):
        raise SystemExit(f'unexpected bytes at {off:#x}: {data[off:off+6].hex()}')
    rel = target - (vm + 2)
    if not 0 <= rel <= 127:
        raise SystemExit(f'cannot use short jump at {off:#x}: rel={rel}')
    data[off:off + 6] = bytes([0xeb, rel, 0x90, 0x90, 0x90, 0x90])

open(path, 'wb').write(data)
PY

printf 'fixed app: %s\n' "$DST"
printf 'flat nibs: %s\n' "$(find "$STORYBOARD" -maxdepth 1 -type f -name '*.nib' | wc -l)"
