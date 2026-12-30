## ADR-0982: ctest asks each test program for its tests when it starts

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** Two runs of the memory check on the same commit (pull request #325) ran 2,931 and 2,267 tests. The second
one left out 719 tests, among them those of the change itself, ran 45 twice, and reported only the one that failed. CMake
4.4 is the cause: `gtest_discover_tests` asks each test program for its tests right after linking it, and all programs of
one folder write the answer to the same file (`cmake_test_discovery_e3b0c44298.json`; the number is the hash of an empty
text, because the name of the target is not passed on). When two programs are linked at the same time, one can read the list of
the other. ctest then calls it with names that it does not have, or never with its own.

**Decision:**

- `CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE` is `PRE_TEST`: ctest asks the programs when it starts, one after the other,
  and each has its own file. A program that cannot be asked stops ctest with an error.
- `AmfTimeDistribution.AnApplicationTurnsTheTimeOverTheRadioOnAndOff` creates the subscriber whose number it uses. It
  relied on `UdmUeauFromUdrIntegration`, which the second run had left out, and so failed.

**Verified.** A small project with 24 programs and 48 tests: the old mode found 40, 33, 32 and 31 different tests in four parallel
builds, the new one all 48, three times. In the tree of v0.5.0 `ctest -N` lists 3,062 tests, none twice, in 3.5 s. Compared with the
sources, only `LabSmoke` is not among them; it needs a running lab and is not part of the build. The repaired test passes with its subscriber deleted
from the UDR beforehand. It goes into v0.4.0, because the third ASan run of pull request 325 left
out tests again and failed in the same test. The whole CI run is that pull request's.

**Limits.** Runs before this change may have left out tests in the same way, and a green check does not show which. ctest starts
later, as it first runs every test program once for its list.

**Rejected alternatives.** *Linking one program at a time:* slower, and it hides the fault. *A folder for each program:* 125
changes, and the next new test would forget it. *Going back to an older CMake:* the other tools would have to stay old too.
