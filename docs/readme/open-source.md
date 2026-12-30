[← README](../../README.md)

<h2 align="center">Open-source products</h2>

**With the license each actually ships under** (from the vcpkg port
metadata and the projects' own LICENSE files — not recalled). P1 is strict OSI-only; the two rows
that need a word are marked.

| Layer | Product | Version | License |
|---|---|---|---|
| CDR analytics / feature store | Apache Doris | 4.1.3 | Apache-2.0 |
| Event bus | Apache Kafka (KRaft) | 3.9.0 | Apache-2.0 |
| Relational | PostgreSQL | 16 | PostgreSQL License |
| Partition automation (`charging` event tables) | pg_partman | 5.5.0 | PostgreSQL License (ADR-0392) |
| Session cache | **Valkey** | 8 | BSD-3-Clause — replaces Redis 7.4 (RSALv2/SSPL, not OSI), per ADR-0044 |
| Inference | ONNX Runtime | 1.23.2 | MIT |
| Model tracking | MLflow | sidecar | Apache-2.0 |
| Model training (sidecars) | scikit-learn · skl2onnx · onnx | sidecar | BSD-3-Clause · Apache-2.0 · Apache-2.0 |
| HTTP/2 · TLS | nghttp2 · OpenSSL · curl | 1.69 · 3.6.3 · 8.21 | MIT · Apache-2.0 · curl |
| Async | Boost.Asio / Beast | 1.91 | BSL-1.0 |
| JSON | nlohmann/json · simdjson | 3.12 · 4.6.6 | MIT · Apache-2.0 OR MIT |
| Kafka client | librdkafka | 2.14.2 | BSD-2-Clause (port metadata unset; LICENSE file verified) |
| DB clients | libpqxx · redis-plus-plus · libmariadb | 8.0.2 · 1.3.15 · 3.4.8 | BSD-3-Clause · Apache-2.0 · LGPL-2.1+ |
| Telemetry · logging | opentelemetry-cpp · spdlog | 1.28 · 1.17 | Apache-2.0 · MIT |
| Auth | jwt-cpp | 0.7.2 | MIT |
| Errors | tl-expected | 1.3.1 | CC0-1.0 — a public-domain dedication OSI declined to list (2012). Permissive; **flagged for P1 review**, not hidden |
| Tests | GoogleTest · libFuzzer | 1.17 | BSD-3-Clause · Apache-2.0 WITH LLVM-exception |
| Operator GUI (`gui/web`) | React · JSON Forms (core/react/vanilla) | 19.3 · 3.8.0 | MIT · MIT |
| GUI build only | TypeScript · Vite (rolldown, lightningcss) | 5.9 · 8.3 | Apache-2.0 · MIT (MIT, MPL-2.0) — whole npm lockfile gated OSI-only by ctest (ADR-0420) |
| Operator GUI identity provider | Keycloak | 26.0 | Apache-2.0 — self-hosted OIDC, authorization-code + PKCE, TOTP MFA (ADR-0441) |
| Settings of all nodes | etcd | 3.6 | Apache-2.0 — a cluster of three members (ADR-1022) |
| PostgreSQL changeover | Patroni | 4.1 | MIT — makes the standby the primary (ADR-1023) |
| Passwords and keys | OpenBao | 2.7 | MPL-2.0 — three servers (ADR-1025) |
