## ADR-1040: A lab opens its ports to its own machine only and has logins for its console

**Date:** 2026-12-31. **Status:** Accepted. Before the load run of v0.5.0, which runs in the Compose installation.

**Context.** Found when the load run was prepared:

- The Compose file published 166 ports on every address of the machine, with them PostgreSQL, Doris (its root user has no password), Valkey and two database screens. Docker's published ports go past a firewall such as ufw.
- The network was fixed at 172.30.0.0/24. A second lab on the machine could not start beside a stopped one.
- Nobody could use the operator console of a new lab: Keycloak had two users, but the console's own database had none, and neither user had the rights for the nodes.

**Decision:**

- **Ports** are published on 127.0.0.1. `LAB_BIND=0.0.0.0` opens them as before, for example for a base station on another machine.
- **`LAB_SUBNET`** gives another network. It is set for each `make lab-…` command.
- **`make lab-operators`** makes two test logins and prints how to use them: `operator.lab` sees all screens and proposes changes, `approver.lab` approves them.
- **`scripts/e2e-voice/load-client.sh`** starts a container in the lab's network, from which a load run reaches the services and databases.

- **The console's key** belongs to the user of the host, as whom the console runs. Before, it could not read the key and started again every minute. `make lab-status` now names a service that started again more than once.

- **Nothing starts on a half-made database.** The first start on TESTMASTER failed: `db-migrate` ran while the databases were still being made. `postgres-chf` now counts as healthy once Patroni calls it primary or standby, which is after they are made; before, 2.6 s too early in a measured start. `doris-schema-init` also waits until Doris has told its disk space. `make lab-phone` on an empty lab waits until the CHF has read the new prices, up to 30 s; before, it granted nothing when the phone was faster.

- **The AMF, the MFAF and the UDSF are called back by name.** They gave others their IP address, which no certificate names, so the SMF could not tell the AMF that a session had ended (seen on TESTMASTER). `self_base_url` has the name, as the other functions have it; `make lab-config` fills it in for Compose and Helm. `make lab-phone` now fails when a certificate is refused. It also sends a public warning, which must reach the simulated gNB; UERANSIM does not know the message, so nothing is seen at the phone.
- **The certificates of a Compose lab have the fixed address of each container.** Whoever finds a function through the NRF gets an address, in 13 places of our code, and TLS compares it with the certificate. In an empty lab the CBCF could not subscribe at the AMF for the answers to emergency warnings, and the MTLF not at the NWDAF. `make lab-config` writes the addresses for `scripts/gen-lab-pki.sh` (`LAB_ADDRESSES`); a lab that runs gets new certificates with the next `make lab-up`.

**Rejected alternatives.**

- *Making the logins at `make lab-up`.* A login with known rights should be something a person asks for.
- *One login that proposes and approves.* The rules of the console forbid it: two persons decide.

**Limits.**

- In Kubernetes a pod has a new address after each start, which no certificate can name. There what is found through the NRF by address is still refused; the functions have to register their FQDN and the others to use it.
- A lab from before this does not get the new Keycloak users: Keycloak reads them only at its first start.
- Who wants the old, open ports after an upgrade has to set `LAB_BIND`.
- Doris still has a root user without a password inside the lab's network.
- `LAB_SUBNET` changes tracked files under `deploy/docker/`; `make lab-config` without it brings them back.

**Verified:** in a new Compose lab on another network, Chrome logged in as `operator.lab` with the client certificate, the password and the code; the six screens opened without an error, with 64 nodes running and 40 of 40 database connections. A changed setting of the product catalogue, its approval by `approver.lab`, the restart and its approval, a new product offering and a customer order went through; `make lab-phone` passed, whichever of the phone's two sessions came first.

**Verified, first start:** `scripts/test/postgres-failover.sh`, 18 of 18, and `doris-schema-init` on an empty Doris, 31 December 2026. The fault of Doris itself did not come up here, only on TESTMASTER.
