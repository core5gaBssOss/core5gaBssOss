-- ADR-1023: the databases on the pair of PostgreSQL servers, and who owns them. Run by the administrator
-- before the migrations (compose `db-migrate`) and on a new cluster. Repeatable.
--
-- `charging`, `orchestration` and `operator_iam` belong to the administrator; their programs get rights
-- on a schema in deploy/db/<database>/80-*.sql. Each of the others has one program, which owns it.
SELECT format('CREATE ROLE %I LOGIN', r)
FROM unnest(ARRAY['udr', 'adrf', 'smsc', 'mmsc', 'keycloak']) AS r
WHERE NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = r) \gexec
-- The login of the standby (deploy/docker/postgres-chf/patroni.yml). Patroni makes it in a new cluster, but not
-- in a database that is older than Patroni (ADR-1033).
SELECT 'CREATE ROLE replicator LOGIN REPLICATION'
WHERE NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'replicator') \gexec
SELECT format('CREATE DATABASE %I', d)
FROM unnest(ARRAY['charging', 'orchestration', 'operator_iam']) AS d
WHERE NOT EXISTS (SELECT 1 FROM pg_database WHERE datname = d) \gexec
-- ADR-1053: the settings of all functions; node-config alone reads and writes them.
SELECT 'CREATE ROLE node_config LOGIN'
WHERE NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'node_config') \gexec
SELECT 'CREATE DATABASE settings OWNER node_config'
WHERE NOT EXISTS (SELECT 1 FROM pg_database WHERE datname = 'settings') \gexec
SELECT format('CREATE DATABASE %I OWNER %I', d, d)
FROM unnest(ARRAY['udr', 'adrf', 'smsc', 'mmsc', 'keycloak']) AS d
WHERE NOT EXISTS (SELECT 1 FROM pg_database WHERE datname = d) \gexec
-- By default everybody may connect to every database.
SELECT format('REVOKE CONNECT, TEMPORARY ON DATABASE %I FROM PUBLIC', datname)
FROM pg_database WHERE datname IN ('udr', 'adrf', 'smsc', 'mmsc', 'keycloak', 'settings') \gexec
