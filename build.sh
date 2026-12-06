#!/bin/bash
# Builds build/libhorseymp.dylib (arm64 + x86_64) against the dev copy's SDL3.
# Run tools/make_dev_copy.sh once first.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
FW="$HERE/build/HorseyMP-dev.app/Contents/Frameworks"
if [[ ! -e "$FW/SDL3.framework/SDL3" ]]; then
  echo "No dev copy yet: run tools/make_dev_copy.sh first." >&2
  exit 1
fi
clang -dynamiclib -arch arm64 -arch x86_64 -O2 -g -Wall -Wextra -Wno-unused-parameter \
  -mmacosx-version-min=14.6 \
  -F"$FW" -framework SDL3 \
  -Wl,-rpath,@executable_path/../Frameworks \
  -install_name @rpath/libhorseymp.dylib \
  -o "$HERE/build/libhorseymp.dylib" "$HERE"/src/*.c
codesign --force --sign - "$HERE/build/libhorseymp.dylib"
echo "Built $HERE/build/libhorseymp.dylib"
