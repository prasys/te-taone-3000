#!/usr/bin/env bash
# Finder, Cmd+Tab and `open` read the app icon through LaunchServices, which keeps a stale
# record for each shared bundle identifier until the rebuilt bundle is re-scanned.
set -uo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <path/to/App.app>" >&2
    exit 2
fi

BUNDLE="$1"
[[ -d "$BUNDLE" ]] || exit 0

LSREGISTER="/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister"
[[ -x "$LSREGISTER" ]] || exit 0

touch "$BUNDLE" 2>/dev/null || true
"$LSREGISTER" -f "$BUNDLE" >/dev/null 2>&1 || true
exit 0
