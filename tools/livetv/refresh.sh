#!/bin/bash
# Makes assets/channels.ini (Live TV's sources) again from assets/radio.txt, the list you edit.
#
#   tools/livetv/refresh.sh                 every source tried; one that does not play is written with enabled = no
#   tools/livetv/refresh.sh --no-check      no source tried (quick, offline)
#   tools/livetv/refresh.sh --if-changed    only when radio.txt (or the converter) is newer than channels.ini: the build's hook
#
# radio.txt: one "Name;url" line per source (or an .m3u). RADIO=/some/other.txt uses another list.
# The Mac preview picks up the new channels.ini by itself within a few seconds; the TV gets it in the next package.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="${RADIO:-$ROOT/assets/radio.txt}"; OUT="$ROOT/assets/channels.ini"; CONV="$ROOT/tools/livetv/convert.py"
CHECK=""; ONLY_CHANGED=0
for a in "$@"; do case "$a" in --no-check) CHECK="--no-check";; --if-changed) ONLY_CHANGED=1;; *) echo "unknown option: $a" >&2; exit 2;; esac; done
if [ ! -f "$SRC" ]; then
  [ $ONLY_CHANGED = 1 ] && { echo "live tv: no $SRC, channels.ini left as it is"; exit 0; }
  echo "no source list at $SRC" >&2; exit 1; fi
if [ $ONLY_CHANGED = 1 ] && [ -f "$OUT" ] && [ "$OUT" -nt "$SRC" ] && [ "$OUT" -nt "$CONV" ]; then echo "live tv: channels.ini is up to date with $(basename "$SRC")"; exit 0; fi
echo "live tv: making channels.ini from $SRC${CHECK:+ (sources not tried)}…"
TMP="$(mktemp "${OUT}.XXXXXX")"; trap 'rm -f "$TMP"' EXIT
python3 "$CONV" "$SRC" $CHECK > "$TMP"   # (into a temporary file first: a failure leaves the old channels.ini as it was)
chmod 644 "$TMP"; mv "$TMP" "$OUT"; trap - EXIT
echo "live tv: wrote $OUT ($(grep -c '^\[' "$OUT") sources)"
