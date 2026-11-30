## ADR-0650: Lab N6 for the UPF: UE pool routed to upf-tun0, IP forwarding and source NAT in the UPF container

**Date:** 2026-11-30. **Status:** Proposed.

**Context.** v0.3.0 item 1 (ADR-0572) ends with "ping through the UE TUN as the end-to-end test".
The UPF side now exists in open PRs:

- the userspace downlink reads packets for UE addresses from the TUN device `upf-tun0` (ADR-0645);
- the userspace N3 uplink writes T-PDUs to it (ADR-0647).

ADR-0647 disclosed what is still missing in the lab, which is outside the UPF:

- no route of the UE pool (10.45.0.0/16, `config/smf.json` `ue_ipv4_pools`) to `upf-tun0`;
- no IP forwarding in the UPF container;
- no NAT.

Without them, an uplink packet written to `upf-tun0` is not forwarded, and a reply to a UE address
has no route back to the UPF. The user approved this change as "the next PR" on 2026-11-29 and
asked for it to proceed on 2026-11-30.

**Decision:**

- **`deploy/docker/upf-entrypoint.sh`** becomes the UPF image's entrypoint.
  - Without `UPF_N6_UE_POOL` it `exec`s `/build/upf` unchanged. Helm and every other deployment
    keep today's behaviour.
  - With the variable set, it starts the UPF and waits up to 30 s for `upf-tun0`, which the UPF
    creates at startup. It then runs `ip route replace <pool> dev upf-tun0`.
  - It also adds `iptables -t nat POSTROUTING -s <pool> ! -o upf-tun0 -j MASQUERADE`, unless the
    rule already exists.
  - SIGTERM and SIGINT are forwarded to the UPF. The script waits until the UPF has exited and
    returns its status.
  - Failures are logged and do not stop the UPF.
- **Compose** (`deploy/docker/docker-compose.yml`, `upf`): `UPF_N6_UE_POOL: 10.45.0.0/16`, the
  SMF's pool, and `sysctls: net.ipv4.ip_forward: 1`. The container already runs as root with
  NET_ADMIN. The generated lab overlay (`make lab-config`) is unchanged, because compose merges the
  environment maps.
- **Image:** `iptables` is added to the runtime packages.

**Verification.**

- `sh -n` passes on the script.
- Signal handling was tested with a stand-in UPF process, with and without `UPF_N6_UE_POOL`:
  SIGTERM reaches it and its exit status (7) is returned.
- `docker compose config` accepts the file, and `tools/lab/gen_compose_config.py --check` passes.
- **Not run:**
  - the route and NAT commands, because this host has no root and no `upf-tun0`;
  - the image build;
  - a UE ping through UERANSIM.

  The end-to-end ping needs the UPF PRs #98 and #101 merged and a lab run. Until it is run and
  recorded, it is not measured.

**Rejected alternatives.**

- *The UPF adds the route itself from a new config key.* It would put deployment networking (NAT,
  forwarding policy) into the NF binary, and touch `nfs/upf` while #98-#101 are open. A PR touches
  one area.
- *Route and NAT on the Docker host.* The UE pool would need host-level routes into the lab
  network, and the rules would live outside the repository and `make lab-up`.
- *A `command:` override in compose instead of an entrypoint script.* It would duplicate the binary
  path and arguments in compose, and still need iptables in the image.

**Disclosed.**

- IPv4 only, for one pool. The SMF's `ue_ipv4_pools` and `UPF_N6_UE_POOL` must be kept equal by
  hand.
- Helm is unchanged: the chart does not set `UPF_N6_UE_POOL`, so a cluster UPF gets no N6 route or
  NAT.
- The NAT is the container's own egress. Nothing in the lab provides a DN beyond what the Docker
  host can reach.
