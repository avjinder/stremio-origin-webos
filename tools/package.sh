#!/bin/bash
# Builds the installable IPK of the native app into dist/ (tools/build.sh webos first when the binary is missing).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APPID="${APPID:-tv.palantir.app}"; TITLE="${TITLE:-Palantir}"   # APPID=tv.palantir.c TITLE="Palantir C" tools/package.sh: another copy beside this one (its own data, log and updates)
BIN="$ROOT/build/webos/stremioorigin"
APPID="$APPID" "$ROOT/tools/build.sh" webos
STAGE="$(mktemp -d)"; trap 'rm -rf "$STAGE"' EXIT
mkdir -p "$STAGE/app/assets"
sed -e "s/\"id\": \"[^\"]*\"/\"id\": \"$APPID\"/" -e "s/\"title\": \"[^\"]*\"/\"title\": \"$TITLE\"/" -e "s/\"vendor\": \"[^\"]*\"/\"vendor\": \"$TITLE\"/" "$ROOT/pkg/appinfo.json" > "$STAGE/app/appinfo.json"
cp "$BIN" "$STAGE/app/stremioorigin"; chmod 755 "$STAGE/app/stremioorigin"
if [ -f "$ROOT/build/webos/libsbengine.so" ]; then cp "$ROOT/build/webos/libsbengine.so" "$STAGE/app/"; else echo "note: no build/webos/libsbengine.so (tools/build-engine.sh webos): torrents will be unavailable"; fi
if [ -f "$ROOT/build/webos/libsbdts.so" ] && ! grep -q sbd_prev_get "$ROOT/build/webos/libsbdts.so" && [ "${SBD_PREVIEW:-1}" != 0 ]; then
  echo "the converter library has no video decoders, so this package would have no seek previews: rebuild it (tools/build-ffmpeg.sh webos), or set SBD_PREVIEW=0 to package it without previews on purpose"; exit 1; fi
if [ -f "$ROOT/build/webos/libsbdts.so" ]; then cp "$ROOT/build/webos/libsbdts.so" "$STAGE/app/"; else echo "note: no build/webos/libsbdts.so (tools/build-ffmpeg.sh webos): DTS-only files will play without sound"; fi
cp "$ROOT"/assets/{icon.png,logo.png,splashicon.png,splashbg.jpg,cacert.pem,whatsnew.json} "$ROOT"/assets/icons*.json "$STAGE/app/assets/"
cp "$ROOT"/pkg/icon.png "$ROOT"/pkg/largeIcon.png "$ROOT"/pkg/bgImage.png "$ROOT"/pkg/imageForRecents.png "$STAGE/app/" # (bgImage / imageForRecents: the launcher's enlarged and recent tiles; made by tools/launcher_art.py)
cp -R "$ROOT/assets/fonts" "$ROOT/assets/i18n" "$ROOT/assets/sounds" "$ROOT/assets/guide" "$STAGE/app/assets/"
if [ -f "$ROOT/assets/channels.ini" ]; then cp "$ROOT/assets/channels.ini" "$STAGE/app/assets/"; echo "your channels: $(grep -c '^\[' "$ROOT/assets/channels.ini") sources from assets/channels.ini"; fi
if [ -f "$ROOT/assets/freechannels.ini" ]; then cp "$ROOT/assets/freechannels.ini" "$STAGE/app/assets/"; echo "free channels: $(grep -c '^\[' "$ROOT/assets/freechannels.ini") sources from assets/freechannels.ini"; fi   # (Live TV > Free Channels)   # (src/core/mychannels.c: this package's own Live TV)
[ -d "$ROOT/third_party/licenses" ] && cp -R "$ROOT/third_party/licenses" "$STAGE/app/licenses" || true
# nothing personal may travel in the package (build paths are not kept: the binary is stripped)
if grep -rl -e "$HOME" -e "$(basename "$HOME")@" "$STAGE" >/dev/null 2>&1; then echo "personal path still in the package:"; grep -rl -e "$HOME" "$STAGE"; exit 1; fi
mkdir -p "$ROOT/dist"
ares-package -n -o "$ROOT/dist" "$STAGE/app"
IPK="$ROOT/dist/${APPID}_$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$STAGE/app/appinfo.json")_arm.ipk"
python3 "$ROOT/tools/scrub_ipk.py" "$IPK" # the archives would record the build machine's user and group
ls -l "$ROOT"/dist/*.ipk
