#!/bin/bash
# Makes a private development copy of the installed game that accepts the mod.
#
#   tools/make_dev_copy.sh            # uses Steam's default library (below)
#   HORSEY_GAME_APP=/path/to/Crispr.app tools/make_dev_copy.sh
#
# What it does (the Steam install itself is never modified):
#   1. copies Crispr.app to build/HorseyMP-dev.app
#   2. re-signs the copy ad hoc without the hardened runtime, so macOS honours
#      DYLD_INSERT_LIBRARIES for it, with get-task-allow so lldb can attach
#
# The copy contains the game's own files: keep it on this machine, never share it.
set -euo pipefail

HERE="$(cd "$(dirname "$0")/.." && pwd)"
GAME="${HORSEY_GAME_APP:-$HOME/Library/Application Support/Steam/steamapps/common/Horsey Game/Crispr.app}"
BUILD="$HERE/build"
OUT="$BUILD/HorseyMP-dev.app"
ENT="$BUILD/dev.entitlements"

if [[ ! -x "$GAME/Contents/MacOS/Crispr" ]]; then
  echo "Game not found at: $GAME" >&2
  echo "Set HORSEY_GAME_APP to your Crispr.app (Steam > Horsey Game > Manage > Browse local files)." >&2
  exit 1
fi

mkdir -p "$BUILD"
if [[ -e "$OUT" ]]; then
  # Only ever remove our own copy inside build/.
  case "$OUT" in
    "$BUILD"/HorseyMP-dev.app) rm -rf -- "${OUT:?}" ;;
    *) echo "Refusing to remove unexpected path: $OUT" >&2; exit 1 ;;
  esac
fi
ditto "$GAME" "$OUT"

# Steam's download turns the framework's symlinks into tiny text files that hold
# the link target, which codesign rejects. Turn them back into real symlinks.
FW="$OUT/Contents/Frameworks/SDL3.framework"
for link in Versions/Current Resources SDL3; do
  p="$FW/$link"
  if [[ -f "$p" && ! -L "$p" && $(stat -f %z "$p") -lt 256 ]]; then
    target="$(cat "$p")"
    rm -f -- "${p:?}"
    ln -s "$target" "$p"
  fi
done

cat > "$ENT" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>com.apple.security.cs.allow-dyld-environment-variables</key><true/>
	<key>com.apple.security.cs.disable-library-validation</key><true/>
	<key>com.apple.security.get-task-allow</key><true/>
</dict>
</plist>
PLIST

# Inner code first, then the app; ad hoc ("-") signature, no hardened runtime.
codesign --force --sign - "$OUT/Contents/Frameworks/SDL3.framework"
codesign --force --sign - "$OUT/Contents/MacOS/libsteam_api.dylib"
codesign --force --sign - --entitlements "$ENT" "$OUT"
codesign --verify --verbose=1 "$OUT"
echo "Dev copy ready: $OUT"
codesign -dv "$OUT" 2>&1 | grep -E "flags=" || true
