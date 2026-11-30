#!/bin/bash
# The GeForce NOW add-on: OpenNOW's account/session core (opennow-core) and native streamer
# (libopennow_streamer_ffi.so), built from OpenNOW's own sources at a fixed release (MIT, https://github.com/OpenCloudGaming/OpenNOW).
# VeyAmux downloads it once and checks it against the SHA-256 in src/GfnAddon.cpp; nothing of it is in the AppImage.
#   build-opennow-addon.sh <add-on version>   ->   dist/veyamux-opennow-<version>.tar.gz
# Needs: git, cargo (Rust 1.85 or newer), clang/libclang, nasm, pkg-config, libdbus-1-dev, libva-dev, libdrm-dev, libopus-dev.
set -euo pipefail
V=${1:?usage: build-opennow-addon.sh <add-on version>}
ONOW_TAG=v1.0.6
ONOW_COMMIT=f9f59c83fee5919725d3b57e1e556502853cce89
ROOT=$(cd "$(dirname "$0")/.." && pwd)
W=${OPENNOW_WORK:-$ROOT/.opennow-build}
mkdir -p "$W"
if [ ! -d "$W/src/.git" ]; then git clone -q https://github.com/OpenCloudGaming/OpenNOW.git "$W/src"; fi
git -C "$W/src" fetch -q --depth 1 origin "$ONOW_COMMIT"
git -C "$W/src" checkout -q "$ONOW_COMMIT"
export CARGO_TARGET_DIR="$W/target" SOURCE_DATE_EPOCH=0
( cd "$W/src/native/opennow-core" && cargo build --release --locked --bin opennow-core )
( cd "$W/src/native/opennow-streamer" && cargo build --release --locked -p opennow-streamer-ffi --features linux-ffmpeg-bundled,linux-vaapi )
S="$W/opennow"
rm -rf "$S" && mkdir -p "$S"
install -m 755 "$W/target/release/opennow-core" "$S/opennow-core"
install -m 755 "$W/target/release/libopennow_streamer_ffi.so" "$S/libopennow_streamer_ffi.so"
strip --strip-unneeded "$S/opennow-core" "$S/libopennow_streamer_ffi.so"
install -m 644 "$W/src/LICENSE" "$S/LICENSE-OpenNOW"
install -m 644 "$W/src/THIRD_PARTY_NOTICES" "$S/THIRD_PARTY_NOTICES-OpenNOW"
install -m 644 "$W/src/native/opennow-streamer/crates/opennow-streamer-ffi/include/opennow_streamer_ffi.h" "$S/opennow_streamer_ffi.h"
cat > "$S/NOTICE.md" <<NOTICE
# VeyAmux GeForce NOW add-on $V

OpenNOW $ONOW_TAG (commit $ONOW_COMMIT), MIT licence (LICENSE-OpenNOW), built unchanged from
https://github.com/OpenCloudGaming/OpenNOW by scripts/build-opennow-addon.sh in https://github.com/8BiTw0LF/VeyAmux:

- opennow-core: GeForce NOW sign-in, library and sessions (native/opennow-core)
- libopennow_streamer_ffi.so: the native streamer (native/opennow-streamer, features linux-ffmpeg-bundled, linux-vaapi).
  It contains FFmpeg built from source (LGPL-2.1-or-later, no GPL or non-free parts), https://ffmpeg.org; the FFmpeg
  version and configure options are those of native/opennow-streamer/vendor/ffmpeg-sys-next at the commit above.
  The Rust crates it uses are listed with their licences in OpenNOW's Cargo.lock files.

OpenNOW and VeyAmux are not affiliated with NVIDIA. GeForce NOW needs your own NVIDIA account.
NOTICE
python3 - "$S" "$V" "$ONOW_TAG" "$ONOW_COMMIT" <<'PY'
import hashlib, json, os, sys
s, v, tag, commit = sys.argv[1:]
files = {f: hashlib.sha256(open(os.path.join(s, f), "rb").read()).hexdigest() for f in sorted(os.listdir(s))}
json.dump({"name": "veyamux-opennow", "version": v, "opennow": tag, "commit": commit, "files": files}, open(os.path.join(s, "manifest.json"), "w"), indent=1)
PY
mkdir -p "$ROOT/dist"
OUT="$ROOT/dist/veyamux-opennow-$V.tar.gz"
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -C "$W" -cf - opennow | gzip -n -9 > "$OUT"
sha256sum "$OUT"
