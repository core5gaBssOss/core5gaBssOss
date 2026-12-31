#!/usr/bin/env bash
# ADR-0384: creates the consolidated domain databases on the postgres-chf instance and applies their
# DDL in file order -- `charging` (one schema per NF: party, product_catalog, subscriber_mgmt,
# balance_mgmt, chf_rating, roaming; deploy/db/charging/*.sql) and `orchestration` (the customer
# onboarding saga, deploy/db/orchestration/schema.sql) and `operator_iam` (the operator GUI's
# identity, access, maker-checker, NF-config-version and audit domain, deploy/db/operator_iam/*.sql,
# ADR-0423) and `keycloak` (the operator GUI's real OIDC IdP, ADR-0441 -- created EMPTY: Keycloak
# migrates and owns that database's schema itself via Liquibase at boot; ours only makes its login).
#
# Patroni runs it in compose on the first primary (deploy/docker/postgres-chf/new-database.sh), and is invoked the same way by CI against its service container. Idempotent on the database
# level (CREATE only if missing); the DDL files themselves assume a fresh database, except
# 31-product-lossless.sql which is re-runnable by design.
set -euo pipefail

DDL_ROOT="${DDL_ROOT:-/domain-ddl}"
PSQL=(psql -v ON_ERROR_STOP=1 -q --username "${POSTGRES_USER:-postgres}")

create_db() {
    local db="$1"
    if [ "$("${PSQL[@]}" -d postgres -Atc "SELECT 1 FROM pg_database WHERE datname = '${db}'")" != "1" ]; then
        "${PSQL[@]}" -d postgres -c "CREATE DATABASE ${db}"
    fi
}

"${PSQL[@]}" -d postgres -f "${DDL_ROOT}/databases.sql"

create_db charging
for f in "${DDL_ROOT}"/charging/*.sql; do
    echo "init-domain-dbs: charging <- $(basename "$f")"
    "${PSQL[@]}" -d charging -f "$f"
done

create_db orchestration
for f in schema 80-owner; do
    echo "init-domain-dbs: orchestration <- ${f}.sql"
    "${PSQL[@]}" -d orchestration -f "${DDL_ROOT}/orchestration/${f}.sql"
done

create_db operator_iam
for f in "${DDL_ROOT}"/operator_iam/*.sql; do
    echo "init-domain-dbs: operator_iam <- $(basename "$f")"
    "${PSQL[@]}" -d operator_iam -f "$f"
done

create_db keycloak
"${PSQL[@]}" -d keycloak -f "${DDL_ROOT}/keycloak/10-owner.sql"
echo "init-domain-dbs: keycloak <- (empty; Keycloak migrates its own schema at boot)"
