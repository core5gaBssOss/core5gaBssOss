-- ADR-1023: `provisioning` has its login (deploy/db/charging/80-owners.sql) and this schema. Repeatable.
DO $$
BEGIN
    IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'provisioning') THEN
        CREATE ROLE provisioning LOGIN;
    END IF;
END $$;
GRANT USAGE ON SCHEMA orchestration TO provisioning;
GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA orchestration TO provisioning;
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA orchestration TO provisioning;
ALTER DEFAULT PRIVILEGES IN SCHEMA orchestration GRANT SELECT, INSERT, UPDATE, DELETE ON TABLES TO provisioning;
ALTER DEFAULT PRIVILEGES IN SCHEMA orchestration GRANT USAGE, SELECT ON SEQUENCES TO provisioning;
