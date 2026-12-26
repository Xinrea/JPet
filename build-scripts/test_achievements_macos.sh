#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/run_test_macos.sh"

run_test "${ROOT_DIR}/tests/achievements_test.cpp"
