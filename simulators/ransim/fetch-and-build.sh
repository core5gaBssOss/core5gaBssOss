#!/usr/bin/env bash
# Fetches and builds UERANSIM (AGPL-3.0) at a pinned commit of the project's public fork,
# github.com/core5gaBssOss/UERANSIM: upstream github.com/aligungr/UERANSIM tag v3.4.0 plus the
# network-requested PDU session modification patch (gNB PDU Session Resource Modify, UE PDU Session
# Modification Command; ADR-0747, amending ADR-0016), IPv6 sessions (ADR-0881), handover
# (ADR-0882), a new uplink tunnel for a running session (ADR-0883) and SMS over NAS for a program
# outside (ADR-0890), branch sms.
# Fetched on demand, never vendored into this repository's git history, run only as an arms-length
# external process. The patched source is public in the fork, as AGPL-3.0 section 13 requires.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VENDOR_DIR="${SCRIPT_DIR}/vendor/UERANSIM"
REPO_URL="https://github.com/core5gaBssOss/UERANSIM.git"
PINNED_COMMIT="f41c57db15aa18b96c4bb87805a4ef4c165a4ee6"  # v3.4.0 (29cfa89) + the patches above
UPSTREAM_BASE="29cfa8914d2db011ae7573fa09d06271928ccb95"  # aligungr/UERANSIM tag v3.4.0

if [ -d "${VENDOR_DIR}" ]; then
  have="$(git -C "${VENDOR_DIR}" rev-parse HEAD 2>/dev/null || echo unknown)"
  if [ "${have}" != "${PINNED_COMMIT}" ]; then
    echo "ransim: ${VENDOR_DIR} is at ${have}, not the pinned ${PINNED_COMMIT}." >&2
    if [ "${have}" = "${UPSTREAM_BASE}" ]; then
      echo "ransim: that is unpatched upstream v3.4.0 (no PDU session modification, IPv6 or handover)." >&2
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
