#!/bin/bash
# TEST-003 mobile: host-only checks. No radio, no USB, no flashing.
set -eu
cd "$(dirname "$0")"
interop/build.sh
cd opene87_app
flutter pub get >/dev/null
flutter analyze
flutter test
