#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd -P)
cd "$here/../../tools/macos/launcher"
unset ANYPS5_LAUNCHER_WINDOW_TESTS
skips=()
while read -r pattern _; do skips+=(--skip "$pattern"); done < <(grep -Ev '^(#|[[:space:]]*$)' "$here/swift-test-skips.txt")
swift --version
if [ "$RUNNER_ENVIRONMENT" = github-hosted ]; then
  exec swift test --only-use-versions-from-resolved-file "${skips[@]}"
fi
tools=$(cd "$RUNNER_TOOL_CACHE" && pwd -P)
job=$(cd "$RUNNER_TEMP" && pwd -P)
free=$(df -g "$tools" | awk 'NR == 2 { print $4 }')
[ "$free" -ge 50 ] || { echo "::error::Only $free GB free on this Mac; the tests need 50"; exit 1; }
options=(--only-use-versions-from-resolved-file --disable-keychain --scratch-path "$tools/launcher-build" --cache-path "$tools/launcher-packages")
nice -n 19 swift build --build-tests --jobs 4 "${options[@]}"
home=$(mktemp -d "$job/launcher-home.XXXXXX")
trap 'rm -rf "$home"' EXIT
temp=$(cd "$(getconf DARWIN_USER_TEMP_DIR)" && pwd -P)
HOME=$home CFFIXED_USER_HOME=$home nice -n 19 sandbox-exec -D BUILD="$tools/launcher-build" -D PACKAGES="$tools/launcher-packages" -D JOB="$job" -D TEMP="$temp" -f "$here/launcher-tests.sb" \
  swift test --skip-build --disable-sandbox "${options[@]}" "${skips[@]}"
