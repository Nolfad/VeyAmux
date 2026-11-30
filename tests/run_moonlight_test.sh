#!/bin/bash
# The Moonlight client (src/Moonlight.cpp) against a pretend Sunshine host (tests/moonlight_mock.py): pairing (also a
# wrong PIN), the app list, launch, the stream's start and quitting.   run_moonlight_test.sh <build dir>
set -eo pipefail
B=${1:-build}
python3 "$(dirname "$0")/moonlight_mock.py" 4821 47989 47984 > /dev/null &
MOCK=$!
trap 'kill $MOCK 2>/dev/null' EXIT
sleep 2
"$B/veyamux-moonlight-test" 127.0.0.1 4821 2>&1 | grep -v '^Moonlight: '
