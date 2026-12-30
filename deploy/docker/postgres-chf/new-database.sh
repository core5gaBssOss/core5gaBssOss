#!/usr/bin/env bash
# ADR-1023: Patroni runs this once, on the first primary of a new cluster.
set -euo pipefail
export PGHOST=/var/run/postgresql POSTGRES_USER=postgres
exec bash /domain-ddl/init-domain-dbs.sh
