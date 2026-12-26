#!/usr/bin/env bash
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

run_test() (
  deps="${VCPKG_INSTALLED_DIR:-${ROOT_DIR}/build/vcpkg_installed}/arm64-osx"
  # macOS mktemp -d can prefer Darwin's default directory over TMPDIR.
  if [[ -n "${TMPDIR:-}" ]]; then
    test_dir="$(mktemp -d "${TMPDIR%/}/jpet.XXXXXX")"
  else
    test_dir="$(mktemp -d)"
  fi
  trap 'rm -rf -- "${test_dir}"' EXIT

  c++ -std=c++17 -Wall -Wextra -I"${ROOT_DIR}/src" -I"${deps}/include" \
    "$@" -o "${test_dir}/test"
  "${test_dir}/test"
)
