## ADR-0801: AKA resynchronisation MAC-S checked with a constant-time compare

**Date:** 2026-12-14. **Status:** accepted.

**Context.** `aka_crypto::verify_and_decode_auts` (`libs/aka-crypto/src/milenage.cpp`), used by the
UDM for SQN resynchronisation (ADR-0037) and now by the HSS (ADR-0796), compared the expected and
received MAC-S with `std::array::operator!=`, which may stop at the first differing byte. MAC-S
authenticates the AUTS token, so an early-exit compare can leak how many leading bytes matched. The
project's Never-repeat list (item 6) requires a constant-time compare for secrets, and the AUSF's
RES* check already uses OpenSSL's `CRYPTO_memcmp`. Found by the HSS work (ADR-0796).

**Decision.** Compare MAC-S with `CRYPTO_memcmp`. Accept/reject results are unchanged; nothing on the
wire changes.

**Verified.** `-fsyntax-only` of `milenage.cpp`; clang-format-18. The existing conformance tests in
`tests/conformance/test_milenage.cpp` (valid AUTS accepted; tampered AUTS and wrong RAND rejected)
cover the behaviour and run in the CI train. A timing difference is not tested: no test here can
measure it reliably, so the change is justified by the code, not by a measurement.

**Rejected alternatives.**
- *A hand-written XOR-accumulate loop.* Rejected: the compiler may optimise it; `CRYPTO_memcmp` is
  the project's existing choice.
