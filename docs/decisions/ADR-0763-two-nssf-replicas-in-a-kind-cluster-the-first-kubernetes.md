## ADR-0763: Two NSSF replicas in a kind cluster: the first Kubernetes run (v0.4.0 track A4, step 1)

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved 2026-12-12: "A4 as described":
build NRF and NSSF images, run them in a kind cluster with NRF 1 replica and NSSF 2, and measure
registration, discovery and a pod kill).

**Context.** ADR-0572 item A4 covers several gaps:
- single replica by design;
- Kubernetes never run: the 37 charts were only `helm lint` / `helm template` checked;
- every chart hard-codes `replicas: 1`;
- AMF and NRF state is held in memory.

The v0.4.0 plan asks first for a cluster run with at least two replicas of one stateless NF. The
NSSF fits: it keeps no state between requests, and its chart said that more than one replica "has
not been verified".

**Decision:** The NSSF chart's replica count becomes a value, `replicaCount`, with a default of 1,
so `helm install` without overrides is unchanged. It was run with 2 replicas, as recorded below. The
NRF stays at 1, because its registry is in memory (ADR-0572 A4). Externalising the NRF and AMF state
is the next A4 step, in its own PR.

**Run (MASTERMIND-007, 2026-12-12, all times UTC).** The setup:
- *Cluster.* kind v0.33.0, Kubernetes v1.37.0 (single node, containerd 2.3.4). kubectl v1.37.4,
  Helm v4.3.3. Namespace `5gc-a4`.
- *Images.* Built from main at `a3ccd79c`, which has the same tree as `00c85bad` after the
  2026-12-12 history rewrite. They were built with the standalone
  `docker build -f deploy/docker/<nf>.Dockerfile -t 5gc-<nf>:latest .` (ADR-0505), Dockerfiles
  unmodified, and loaded with `kind load docker-image`.
  - `5gc-nrf:latest` (201 MB) took 6,055 s, mostly vcpkg building onnxruntime and other packages
    from source.
  - `5gc-nssf:latest` (217 MB) took 104 s, reusing the cached layers.
- *Certificates.* `scripts/helm/lab-pki-secrets.sh nrf nssf` piped into `kubectl apply`. The
  generated `certs/` were not committed.
- *Client.* An in-cluster pod (curlimages/curl 8.11.1) with an AMF certificate from the same lab
  CA. It registered as an AMF consumer and took `client_credentials` tokens for `nnrf-disc` and
  `nnssf-nsselection`. Requests went through the Service names `nrf` and `nssf`, so kube-proxy
  balanced each new connection.

Results:
- *Install.* `helm install nrf` and `helm install nssf -f values-nssf.yaml` (`replicaCount: 2`) were
  deployed at 14:28:15–16, giving 3 pods Running. The charts have no readiness probes, so
  registration was checked in the logs.
- *Registration.* The NRF logged `registered new NF instance 0f2c186f-…` and `a989a3c1-…` (type
  NSSF) at 14:28:16.500 and .501: two instances with distinct `nfInstanceId`s and their own pod IPs.
  Each NSSF first logged the expected token refusal before NFRegister (ADR-0499 bootstrap order).
- *Discovery.* `GET /nnrf-disc/v1/nf-instances?target-nf-type=NSSF&requester-nf-type=AMF` returned
  both instances.
- *Service.* `NSSelectionGet` (`/nnssf-nsselection/v2/network-slice-information?nf-type=AMF&nf-id=…`)
  returned 200 with `allowedNssaiList`. With `slice-info-request-for-registration` it also returned
  200 (allowed and configured S-NSSAI sst 1).
- *Pod kill.* `kubectl delete pod` of instance `a989a3c1` at 14:29:22.307, while a probe made one
  discovery request and one `NSSelectionGet` every 2 s, each on a new connection.
  - Replacement. Deployment created a replacement pod at once. It registered at 14:29:22.816
    (0.5 s after the delete) under a new `nfInstanceId` (`5ef2cd6e-…`), because the UUID is
    generated per process start.
  - Stale entry. Discovery returned 3 instances, including the deleted one, until 14:29:53, and 2
    from 14:29:55. The NRF logged `missed its heartBeatTimer -- deregistering` for `a989a3c1` at
    14:29:55.829, 33.5 s after the delete.
  - Service continuity. The surviving instance was in every response. All 45 `NSSelectionGet`
    requests returned 200, in 4.9–6.6 ms. The pods' `nssf_ns_selection_total` counters (27 + 18 = 45)
    show that none reached the deleted pod.

**Rejected alternatives.**
- *`kubectl scale` without a chart change.* The next `helm upgrade` would reset it.
- *`replicas: {{ .Values.replicaCount | default 1 }}`.* `default` would turn an explicit 0 into 1,
  so the release could not be scaled to zero.
- *Two NRF replicas first.* The NRF's registry is per process, so two replicas would answer
  discovery differently. That is the state-externalisation step, not this one.
- *Port-forward from the host.* A port-forward to a Service pins one pod, so it would not have
  exercised the balancing.

**Disclosed.**
- *Stale registration window.* For up to about 35 s after an NSSF pod dies, NRF discovery still
  lists its IP, and a consumer that connects to that IP directly fails. Cause: the NSSF sends no
  NFDeregister (Nnrf_NFManagement `DELETE /nf-instances/{nfInstanceID}`, `TS29510_Nnrf_NFManagement.yaml`) on SIGTERM, and the NRF sweeps every 5 s for instances whose
  heartbeat is older than 30 s plus a 5 s margin. Consumers that use the Service name were
  unaffected. Deregistering on SIGTERM is a code change for a later PR.
- *Untested path.* No request was in flight on the deleted pod when it died; the probe's earlier
  requests had landed on the other pod.
- *Single host.* The cluster has one node, and no NF other than the NRF and NSSF was deployed. Still
  open in A4: charts for Postgres, Valkey, Doris and Kafka; NRF/AMF state externalised; a multi-node
  run.
- *No readiness probes.* The charts have none, so a pod is "Ready" as soon as its process starts.
- *Chart template differs from the run.* The template in this PR drops the `| default 1` the run
  used. It was checked on this branch (`0ce8db1e`) with Helm v4.3.3:
  - `helm lint deploy/helm/nssf` gave 1 chart linted, 0 failed (only the usual icon INFO line).
  - `helm template` rendered `replicas: 1` with no values, `replicas: 2` with
    `--set replicaCount=2`, and `replicas: 0` with `--set replicaCount=0`.
  - The Deployment the run used rendered the same `replicas: 2`.
