## ADR-1025: The passwords and keys of the nodes are in OpenBao

**Date:** 2026-12-30. **Status:** Accepted. Builds ADR-0560.

**Context.** Every password and key of a node was a file on the certificate volume, which all nodes of the lab mount. So each node could read the secrets of every other one, there was no record of who read what, and a copy of the disk held them all. The user asked for all security fixes in v0.5.0.

**Decision:**

- **Three OpenBao servers** (MPL-2.0) hold the secrets, encrypted, and copy them to each other (Raft). One can fail.
- **`secrets.txt`** in `deploy/docker/openbao/` lists the files of each node: the Valkey passwords, the keys that encrypt SIM keys, contexts and settings, the private keys that sign tokens and open a SUCI, the RADIUS secrets, the key of the SEPP that hides addresses, and the keys of the Ambient IoT devices.
- **`setup.sh`** runs before the nodes. It prepares OpenBao the first time, moves each listed file into it, compares it there, and only then leaves a link in its place. An upgraded lab moves its existing files the same way.
- **`with-secrets.sh`** starts a node: it logs in with the certificate of the node, writes the secrets of that node into memory (a tmpfs), gives the login back and becomes the program. The programs did not change: they read the same paths.
- **One policy for each node:** it can read its own secrets, and write none.
- **The first administrator token is revoked** at the end of the preparation. `recovery.txt` keeps the recovery key; the operator should move it off the machine.
- **The key that opens OpenBao** is a file only its own user can read, which no node runs as. So the servers open by themselves after a restart.
- **Changing, saving, going back.** A changed key is a file until the operator moves it (`secrets changed`) and restarts its node. `make lab-backup` saves a copy of OpenBao. `make lab-rollback` puts everything back into files, because v0.4.0 has no OpenBao.

**Found by the tests, and corrected.**

- The nodes could read the key that opens OpenBao: all files of the volume belong to their user. OpenBao has a user of its own now.
- The setup asked only the first of the three servers, so the lab would not have started without that one.

**Rejected alternatives.**

- Asking OpenBao from the programs: a new dependency and a new way to fail in each of them (ADR-0560).
- An agent beside each node: 30 more containers in the lab; the secrets do not change while a node runs.
- Opening the servers by hand: after a power failure the whole core would wait for a person.

**Limits.**

- A node that starts needs one of the three servers and the majority of them. A running node does not.
- A changed password is used after a restart of the node.
- The TLS key of each node is still a file: it is what a node logs in with. The nodes of the lab share the certificate volume and one user, so a node that is broken into could take the TLS key of another and get its secrets too. In Kubernetes each node has only its own.
- The key that opens OpenBao is on the same machine. That protects a copy of the database, not the machine; a real installation puts it into a hardware module (OpenBao supports PKCS#11).
- The backup does not hold the key that opens it; the operator must keep `seal.key` elsewhere. Before this version the backup did not hold the SIM keys' key at all.
- The log of who read what is not switched on yet.
- The Helm charts still use Kubernetes Secrets, the fallback of ADR-0560.
- Still files: the client secret of the console, which Keycloak sets up; the passwords of the Valkey servers themselves; the certificates of CAPIF for its applications.
