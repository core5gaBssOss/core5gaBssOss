-- ADR-1023: a login for each program, with rights on its own schema only. Repeatable.
--
-- No password here: the lab lets a login in by the certificate of its program; another deployment may
-- set a password (ALTER ROLE chf PASSWORD ...). Partition maintenance and migrations stay with the administrator.
DO $$
DECLARE
    login TEXT;
BEGIN
    FOREACH login IN ARRAY ARRAY['chf', 'product_catalog', 'subscriber_management', 'balance_management',
                                 'roaming_interconnect', 'provisioning'] LOOP
        IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = login) THEN
            EXECUTE format('CREATE ROLE %I LOGIN', login);
        END IF;
    END LOOP;
    -- The standby copies the primary with this one (deploy/docker/postgres-chf/patroni.yml).
    IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'replicator') THEN
        CREATE ROLE replicator LOGIN REPLICATION;
    END IF;
END $$;

DO $$
DECLARE
    own RECORD;
BEGIN
    FOR own IN SELECT * FROM (VALUES ('chf_rating', 'chf'),
                                     ('product_catalog', 'product_catalog'),
                                     ('party', 'subscriber_management'),
                                     ('subscriber_mgmt', 'subscriber_management'),
                                     ('balance_mgmt', 'balance_management'),
                                     ('roaming', 'roaming_interconnect')) AS o(space, login) LOOP
        EXECUTE format('GRANT USAGE ON SCHEMA %I TO %I', own.space, own.login);
        EXECUTE format('GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA %I TO %I', own.space, own.login);
        EXECUTE format('GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA %I TO %I', own.space, own.login);
        -- What a later migration adds.
        EXECUTE format('ALTER DEFAULT PRIVILEGES IN SCHEMA %I GRANT SELECT, INSERT, UPDATE, DELETE ON TABLES TO %I',
                       own.space, own.login);
        EXECUTE format('ALTER DEFAULT PRIVILEGES IN SCHEMA %I GRANT USAGE, SELECT ON SEQUENCES TO %I', own.space,
                       own.login);
    END LOOP;
END $$;

-- What still reaches into the space of another program, table by table, until it asks the owner.

-- Does the product of a subscription exist?
GRANT USAGE ON SCHEMA product_catalog TO subscriber_management;
GRANT SELECT ON product_catalog.product_offering TO subscriber_management;

-- The TMF651 agreements behind the interconnect agreements.
GRANT USAGE ON SCHEMA subscriber_mgmt TO roaming_interconnect, provisioning;
DO $$
DECLARE
    t TEXT;
BEGIN
    FOR t IN SELECT tablename FROM pg_tables WHERE schemaname = 'subscriber_mgmt' AND tablename LIKE 'agreement%' LOOP
        EXECUTE format('GRANT SELECT, INSERT, UPDATE, DELETE ON subscriber_mgmt.%I TO roaming_interconnect', t);
    END LOOP;
    FOR t IN SELECT sequencename FROM pg_sequences WHERE schemaname = 'subscriber_mgmt' AND sequencename LIKE 'agreement%' LOOP
        EXECUTE format('GRANT USAGE, SELECT ON SEQUENCE subscriber_mgmt.%I TO roaming_interconnect', t);
    END LOOP;
END $$;

-- An order: the customer, the subscription, the first balance.
GRANT USAGE ON SCHEMA party, balance_mgmt TO provisioning;
-- ADR-1082: provisioning asks the product catalogue; what an earlier version was given is taken back.
REVOKE ALL ON ALL TABLES IN SCHEMA product_catalog FROM provisioning;
REVOKE ALL ON SCHEMA product_catalog FROM provisioning;
GRANT SELECT, INSERT ON party.individual, party.contact_medium, party.individual_identification,
    subscriber_mgmt.subscriber_lifecycle_event, balance_mgmt.adjust_balance TO provisioning;
GRANT SELECT, INSERT, UPDATE ON subscriber_mgmt.account, subscriber_mgmt.subscriber,
    subscriber_mgmt.product_subscription, subscriber_mgmt.resource, balance_mgmt.bucket TO provisioning;
GRANT SELECT, INSERT, UPDATE, DELETE ON balance_mgmt.bucket_logical_resource, balance_mgmt.spending_limit TO provisioning;
-- ADR-1083: purses and the members of a balance are written by the balance management alone.
REVOKE ALL ON balance_mgmt.purse, balance_mgmt.bucket_related_party FROM provisioning;

-- Who may insert into a table may also take the numbers that its columns count with.
DO $$
DECLARE
    needed RECORD;
BEGIN
    FOR needed IN
        SELECT DISTINCT s.oid::regclass AS sequence, r.rolname AS login
        FROM pg_class s
        JOIN pg_depend d ON d.objid = s.oid AND d.deptype IN ('a', 'i') AND d.refclassid = 'pg_class'::regclass
        JOIN pg_roles r ON r.rolname IN ('roaming_interconnect', 'provisioning')
        WHERE s.relkind = 'S' AND has_table_privilege(r.oid, d.refobjid, 'INSERT')
    LOOP
        EXECUTE format('GRANT USAGE, SELECT ON SEQUENCE %s TO %I', needed.sequence, needed.login);
    END LOOP;
END $$;
