#!/usr/bin/env bash
# Fetches and builds UERANSIM (AGPL-3.0) at a pinned commit of the project's public fork,
# github.com/core5gaBssOss/UERANSIM: upstream github.com/aligungr/UERANSIM tag v3.3.0 plus the
# network-requested PDU session modification patch (gNB PDU Session Resource Modify, UE PDU Session
# Modification Command; ADR-0747, amending ADR-0016) and IPv6 sessions (ADR-0881), branch
# ipv6-pdu-sessions.
# Fetched on demand, never vendored into this repository's git history, run only as an arms-length
# external process. The patched source is public in the fork, as AGPL-3.0 section 13 requires.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VENDOR_DIR="${SCRIPT_DIR}/vendor/UERANSIM"
REPO_URL="https://github.com/core5gaBssOss/UERANSIM.git"
PINNED_COMMIT="0b8ae57fe5ebe1ed0918d6115e495dabda4b5bb5"  # v3.3.0 (6bf5a1a9) + modification + IPv6 patches
UPSTREAM_BASE="6bf5a1a96aaef6ae8778b9d8b477ac6e2bbf8156"  # aligungr/UERANSIM tag v3.3.0

if [ -d "${VENDOR_DIR}" ]; then
  have="$(git -C "${VENDOR_DIR}" rev-parse HEAD 2>/dev/null || echo unknown)"
  if [ "${have}" != "${PINNED_COMMIT}" ]; then
    echo "ransim: ${VENDOR_DIR} is at ${have}, not the pinned ${PINNED_COMMIT}." >&2
    if [ "${have}" = "${UPSTREAM_BASE}" ]; then
      echo "ransim: that is unpatched upstream v3.3.0 (no PDU session modification support)." >&2
    fi
    echo "ransim: delete ${VENDOR_DIR} and re-run this script to fetch the pinned commit." >&2
    exit 1
  fi
  echo "ransim: ${VENDOR_DIR} already at the pinned commit, skipping clone."
else
  echo "ransim: cloning UERANSIM @ ${PINNED_COMMIT}..."
  git clone "${REPO_URL}" "${VENDOR_DIR}"
  git -C "${VENDOR_DIR}" checkout "${PINNED_COMMIT}"
fi

echo "ransim: building (cmake + make)..."
cd "${VENDOR_DIR}"
make build

echo "ransim: build complete -- binaries in ${VENDOR_DIR}/build/"
