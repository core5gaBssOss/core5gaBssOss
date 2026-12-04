#!/usr/bin/env bash
# Builds mouse07410/asn1c (BSD-2-Clause, https://github.com/mouse07410/asn1c) at a pinned commit
# into build-tools/asn1c-aper/. libs/ngap-generated is generated with it (ADR-0659): its Aligned
# PER (X.691) runtime matches an independent implementation (pycrate) byte for byte on the NGAP
# transfers, which the project's own patch to vanilla asn1c 0.9.29 (ADR-0031) did not.
#
# libs/li-generated still uses scripts/setup-asn1c.sh (vanilla 0.9.29 + ADR-0031's patch).
#
# build-tools/ is gitignored; this script is how dev machines and CI reproduce the tool.
# Idempotent: safe to re-run. Needs git, autoconf, automake, libtool, bison, flex and a C compiler.
#
# Usage: scripts/setup-asn1c-aper.sh

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# ADR-0664: the canonical path. On a self-hosted runner build-tools is a symlink into a cache
# that several runners of one machine share; resolved through each runner's own workspace, the
# prefix compiled into asn1c differed per runner, so each saw the other's build as foreign and
# rebuilt it, deleting it under a build that was using it.
mkdir -p "${ROOT_DIR}/build-tools"
BUILD_TOOLS_DIR="$(cd -P "${ROOT_DIR}/build-tools" && pwd)"
ASN1C_REPO="https://github.com/mouse07410/asn1c.git"
# 2026-11-14 "fix(asn1fix): reject reversed constraint ranges before int". A full commit hash, so
# the checkout is the reviewed source and nothing else.
ASN1C_COMMIT="eee4dd9c26bb64614730f31a328d6cabb74f7129"
ASN1C_PREFIX="${BUILD_TOOLS_DIR}/asn1c-aper"
WORK_DIR="${BUILD_TOOLS_DIR}/.asn1c-aper-src"
STAMP="${ASN1C_PREFIX}/.commit"

# ADR-0664: one build at a time per build-tools directory; a second caller waits, then reuses it.
exec 9>"${BUILD_TOOLS_DIR}/.asn1c-aper.lock"
flock 9

# Same reuse rule as setup-asn1c.sh (ADR-0598): asn1c compiles <prefix>/share/asn1c into its binary,
# so a cached build is reused only if it was built here, at this commit, and its skeletons exist.
if [[ -x "${ASN1C_PREFIX}/bin/asn1c" && -f "${STAMP}" ]]; then
    BUILT_SKELETONS="$(grep -aoE '/[^[:cntrl:]]*/share/asn1c' "${ASN1C_PREFIX}/bin/asn1c" | head -n 1 || true)"
    if [[ "$(cat "${STAMP}")" == "${ASN1C_COMMIT}" &&
          "${BUILT_SKELETONS}" == "${ASN1C_PREFIX}/share/asn1c" &&
          -f "${ASN1C_PREFIX}/share/asn1c/asn_application.h" ]]; then
        echo "asn1c (mouse07410 ${ASN1C_COMMIT:0:8}) already built at ${ASN1C_PREFIX}/bin/asn1c."
        exit 0
    fi
fi
echo "Building asn1c (mouse07410 ${ASN1C_COMMIT:0:8}) into ${ASN1C_PREFIX} (ADR-0659)..."
rm -rf "${ASN1C_PREFIX}" "${WORK_DIR}"
mkdir -p "${BUILD_TOOLS_DIR}"

git init -q "${WORK_DIR}"
git -C "${WORK_DIR}" remote add origin "${ASN1C_REPO}"
git -C "${WORK_DIR}" fetch -q --depth 1 origin "${ASN1C_COMMIT}"
git -C "${WORK_DIR}" checkout -q FETCH_HEAD
if [[ "$(git -C "${WORK_DIR}" rev-parse HEAD)" != "${ASN1C_COMMIT}" ]]; then
    echo "error: fetched $(git -C "${WORK_DIR}" rev-parse HEAD), expected ${ASN1C_COMMIT}" >&2
    exit 1
fi

cd "${WORK_DIR}"
autoreconf -i >/dev/null
./configure --prefix="${ASN1C_PREFIX}" >/dev/null
# -fno-strict-aliasing: the same precaution as setup-asn1c.sh (ADR-0483); asn1c's tail-queue macros
# alias anonymous struct types.
make CFLAGS="-g -O2 -fno-strict-aliasing" -j"$(nproc)" >/dev/null
make install >/dev/null
echo "${ASN1C_COMMIT}" > "${STAMP}"
rm -rf "${WORK_DIR}"
echo "asn1c (mouse07410 ${ASN1C_COMMIT:0:8}) installed to ${ASN1C_PREFIX}"
