## ADR-1021: The containers run without root and their packages are scanned

**Date:** 2026-12-30. **Status:** Accepted (user, 2026-12-30: all security fixes go into v0.5.0).

**Context.** All 63 images ran as root, so a fault in one program gave an attacker root in its container. Nothing checked the packages in the images for known faults.

**Decision:**

- 62 images run as user 10001 in group 0. The key files are 0640 with group 0, so no file right becomes wider. In Compose `pki-init` gives the certificates and the volumes to this user, also those of an earlier release; the key of the lab CA stays with root.
- In Compose these services have no capabilities and `no-new-privileges`. In Helm the pods have `runAsNonRoot`, `fsGroup`, the default seccomp profile and no privilege escalation.
- The N3IWF, the TNGF and the P-CSCF need rights for IPsec and tunnels. Only their program gets these, as file capabilities.
- The operator GUI runs as the user of the host, whose secret (0600) it reads.
- `scripts/ci/image_packages.py` makes one image with the packages of all images, and CI scans it with Trivy (Apache-2.0). A fault of level HIGH or CRITICAL that has a fix fails. The same script fails when an image runs as root.

**Rejected.**

- The keys readable for everyone: any program in a container could then read them.
- To build and scan all 62 images in CI: hours for the same list of packages.

**Limits.**

- The UPF still runs as root: it loads kernel programs and sets routes and NAT.
- The scan does not cover the C++ libraries of vcpkg, and not the images of others (PostgreSQL, Valkey, Kafka, Doris, Keycloak).
- Compose services share one volume with all keys. In Helm each has its own.
- No run in Kubernetes. The images themselves were not built: the programs of this build ran as 10001 without capabilities in the runtime base.

**Verified.** 2026-12-30: 56 programs started as user 10001 without capabilities and found no file closed to them; the N3IWF and the TNGF opened port 500 with their two capabilities only.

**2026-12-30, later the same day.** The scan found ten faults in the base image that have a fix: five in system packages, five in `pebble`, a service manager of Ubuntu written in Go. Each image installs the updates of its base now, and removes `pebble`, which nothing here uses. `scripts/ci/image_packages.py` refuses an image that does not.
