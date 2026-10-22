#!/usr/bin/env bash
# Fails when a binary asks for a newer glibc than the release promises.
#
# An AppImage keeps the glibc of the machine that built it: everything else the
# binary links travels inside the file. So a build on Ubuntu 24.04 asks for
# GLIBC_2.38 and dies at load time on 22.04, and nothing in the build notices.
# This reads the versioned symbols the loader will demand and compares the
# highest one with the floor.
#
# Usage: packaging/linux/check-glibc-floor.sh <binary> [floor]
# Exit codes: 0 ok, 1 missing input, 2 the binary needs a newer glibc.
set -euo pipefail

binary=${1:-}
floor=${2:-2.35}

if [ -z "${binary}" ] || [ ! -f "${binary}" ]; then
  echo "glibc-floor: no binary at '${binary}'" >&2
  exit 1
fi
if ! command -v readelf >/dev/null 2>&1; then
  echo "glibc-floor: readelf not found (install binutils)" >&2
  exit 1
fi

versions=$(readelf --version-info "${binary}" \
  | grep -o 'GLIBC_[0-9][0-9.]*' \
  | sed 's/^GLIBC_//' \
  | sort -uV || true)

if [ -z "${versions}" ]; then
  echo "glibc-floor: ${binary} needs no glibc symbols"
  exit 0
fi

newer() {
  [ "$(printf '%s\n%s\n' "${floor}" "$1" | sort -V | tail -n1)" != "${floor}" ]
}

highest=$(printf '%s\n' "${versions}" | tail -n1)
if newer "${highest}"; then
  echo "glibc-floor: ${binary} needs GLIBC_${highest}, above the ${floor} floor:" >&2
  for version in ${versions}; do
    newer "${version}" && echo "  GLIBC_${version}" >&2
  done
  exit 2
fi

echo "glibc-floor: ${binary} tops out at GLIBC_${highest}, within the ${floor} floor"
