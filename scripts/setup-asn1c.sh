#!/usr/bin/env bash
# Downloads vanilla asn1c 0.9.29 (BSD-licensed, https://github.com/vlm/asn1c) and builds it to
# build-tools/asn1c/, then applies this project's Aligned PER (X.691) patch to its skeleton
# sources -- see docs/DECISIONS.md ADR-0031 for why: vanilla asn1c only ever shipped Unaligned
# PER, which real gNB/UE peers speaking TS 38.413 Aligned PER cannot decode. The patch is
# self-authored from the X.691 spec text (not copied from any other asn1c fork -- a different
# fork, osmocom/asn1c's aper-prefix branch, was tried first and abandoned: its compiler cannot
# parse the real NGAP-17.9 module, and its runtime skeleton is ABI-incompatible with vanilla
# 0.9.29's newer asn_bit_data_t-based architecture).
#
# build-tools/ is gitignored (matches the existing build-*/ ignore pattern) -- this script is how
# every dev machine and CI reproduces it, since committing a patched compiler's build output isn't
# appropriate for this repo. Idempotent: safe to re-run.
#
# Usage: scripts/setup-asn1c.sh

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# ADR-0664: the canonical path. On a self-hosted runner build-tools is a symlink into a cache
# that several runners of one machine share; resolved through each runner's own workspace, the
# prefix compiled into asn1c differed per runner, so each saw the other's build as foreign and
# rebuilt it, deleting it under a build that was using it.
mkdir -p "${ROOT_DIR}/build-tools"
BUILD_TOOLS_DIR="$(cd -P "${ROOT_DIR}/build-tools" && pwd)"
ASN1C_VERSION="0.9.29"
ASN1C_PREFIX="${BUILD_TOOLS_DIR}/asn1c"
WORK_DIR="${BUILD_TOOLS_DIR}/.asn1c-src"

# ADR-0664: one build at a time per build-tools directory; a second caller waits, then reuses it.
exec 9>"${BUILD_TOOLS_DIR}/.asn1c.lock"
flock 9

# asn1c compiles its skeleton directory (<prefix>/share/asn1c) into the binary as an absolute path.
# A cached build is reusable only if that path is this checkout's own and still holds the
# skeletons: a runner cache built under the repo's former name pointed at a directory that was
# later removed, and every asn1c-generated file then failed on a missing asn_application.h
# (ADR-0598). Such a build is removed and rebuilt here rather than reused.
if [[ -x "${ASN1C_PREFIX}/bin/asn1c" ]]; then
    BUILT_SKELETONS="$(grep -aoE '/[^[:cntrl:]]*/share/asn1c' "${ASN1C_PREFIX}/bin/asn1c" | head -n 1 || true)"
    if [[ "${BUILT_SKELETONS}" == "${ASN1C_PREFIX}/share/asn1c" &&
          -f "${ASN1C_PREFIX}/share/asn1c/asn_application.h" ]]; then
        echo "asn1c already built at ${ASN1C_PREFIX}/bin/asn1c -- remove that directory to rebuild from scratch."
        exit 0
    fi
    echo "asn1c at ${ASN1C_PREFIX}/bin/asn1c reads its skeletons from '${BUILT_SKELETONS:-<not found>}'," \
        "not ${ASN1C_PREFIX}/share/asn1c (or they are missing) -- rebuilding (ADR-0598)."
    rm -rf "${ASN1C_PREFIX}"
fi

mkdir -p "${WORK_DIR}"
cd "${WORK_DIR}"

if [[ ! -f "asn1c-${ASN1C_VERSION}.tar.gz" ]]; then
    echo "Downloading asn1c ${ASN1C_VERSION} release tarball..."
    curl -fsSL -o "asn1c-${ASN1C_VERSION}.tar.gz" \
        "https://github.com/vlm/asn1c/releases/download/v${ASN1C_VERSION}/asn1c-${ASN1C_VERSION}.tar.gz"
fi

rm -rf "asn1c-${ASN1C_VERSION}"
tar xzf "asn1c-${ASN1C_VERSION}.tar.gz"
cd "asn1c-${ASN1C_VERSION}"

echo "Applying Aligned PER patch (docs/DECISIONS.md ADR-0031)..."
patch -p1 < "${ROOT_DIR}/scripts/patches/asn1c-aligned-per.patch"

echo "Configuring and building..."
./configure --prefix="${ASN1C_PREFIX}"
# -fno-strict-aliasing: vanilla asn1c 0.9.29's libasn1fix/asn1fix_constr.c builds three
# TQ_HEAD(asn1p_expr_t) tail-queue locals (root_list, ext_list, and a TQ_HEAD(...)* cur_list that
# aliases whichever of the first two is active) -- the TQ_HEAD(type) macro
# (libasn1parser/asn1p_list.h:7) expands to an anonymous struct at EVERY use site, so root_list,
# ext_list, and *cur_list are three structurally-identical but nominally distinct C types.
# Assigning &root_list/&ext_list into cur_list through a (void*) cast is a strict-aliasing
# violation -- real, confirmed undefined behavior, not a guess: a GCC-15.2-compiled asn1c segfaults
# (SIGSEGV, write to a read-only .text page) in asn1f_fix_constr_ext at asn1fix_constr.c:144's
# `TQ_ADD(cur_list, ...)`, because cur_list->tq_tail is read back corrupted -- confirmed via gdb
# backtrace, reproduced directly on the host (no Docker involved), and confirmed GCC-version-
# sensitive: GCC 13.3 does not miscompile this, GCC 15.2 does, and a plain -O0 rebuild (any
# optimization disabled) does not crash either, pointing squarely at a TBAA-driven optimization
# exploiting the aliasing UB. This flag is the standard fix for exactly this class of bug (same one
# the Linux kernel and CPython build with) and is a no-op on compilers that don't need it, so it is
# safe and correct on every GCC version this project builds with, not just 15.2 -- verified: with
# this flag the GCC-15.2 build generates the NGAP codec successfully and the output is byte-
# identical (ignoring the invocation-path header comment) to the known-good pre-patch generation.
# See ADR-0483.
make CFLAGS="-g -O2 -fno-strict-aliasing" -j"$(nproc)"
make install

echo "asn1c ${ASN1C_VERSION} (Aligned PER patched) installed to ${ASN1C_PREFIX}"
