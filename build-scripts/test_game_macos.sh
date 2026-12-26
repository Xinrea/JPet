#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/run_test_macos.sh"

run_test -Werror "${ROOT_DIR}/tests/game_test.cpp" "${ROOT_DIR}/src/GameRules.cpp"
