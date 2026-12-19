#!/usr/bin/env bash
# Opens the Godot project headless: imports assets, then runs the main scene
# (the Devkit, with the sandbox and the substance designer) for a few hundred
# frames. Fails if Godot crashes or prints any error, other than the leak
# reports Godot prints when --quit-after stops it mid-frame.
#
# Usage: godot_smoke.sh <path to godot binary> [frames]
set -uo pipefail

GODOT="$1"
FRAMES="${2:-600}"
PROJECT="$(cd "$(dirname "$0")/../../game" && pwd)"
LOG="$(mktemp)"

"$GODOT" --version

# Godot 4.8's editor crashes on exit when it discovers a GDExtension during a
# first headless import. Listing the extension up front, as the editor would
# have after its first run, avoids that.
mkdir -p "$PROJECT/.godot"
if [ ! -f "$PROJECT/.godot/extension_list.cfg" ]; then
	echo "res://alchemixel.gdextension" > "$PROJECT/.godot/extension_list.cfg"
fi

check() {
	local what="$1" status="$2"
	local errors
	errors="$(grep -E '^(ERROR|SCRIPT ERROR|USER ERROR|USER SCRIPT ERROR):' "$LOG" | grep -v 'leaked at exit' || true)"
	if [ "$status" -ne 0 ] || [ -n "$errors" ]; then
		echo "::group::$what log"
		cat "$LOG"
		echo "::endgroup::"
		if [ "$status" -ne 0 ]; then
			echo "::error::$what: Godot exited with status $status"
		fi
		if [ -n "$errors" ]; then
			while IFS= read -r line; do echo "::error::$what: $line"; done <<< "$errors"
		fi
		exit 1
	fi
	echo "$what: ok"
}

timeout 300 "$GODOT" --headless --path "$PROJECT" --import > "$LOG" 2>&1
check "Import" $?

timeout 300 "$GODOT" --headless --path "$PROJECT" --quit-after "$FRAMES" > "$LOG" 2>&1
check "Run $FRAMES frames" $?
