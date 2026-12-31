-- ADR-1033, for ADR-0817: the audit trail of the balances has a partition for each day, like the other
-- event tables of 70-partition-management.sql, so that a vacuum has little to read at a time.
--
-- The rows that are there stay where they are: the old table becomes one partition, for everything up to
-- the day after the newest row. Nothing is copied; one index is built. Repeatable.
SET search_path TO balance_mgmt;
SET timezone TO 'UTC'; -- the days of the partitions
DO $$
DECLARE
    v_until date;
BEGIN
    IF (SELECT relkind FROM pg_class WHERE oid = 'balance_mgmt.audit_record'::regclass) = 'p' THEN
        RETURN;
    END IF;
    SELECT max(recorded_at)::date + 1 INTO v_until FROM audit_record; -- NULL: it is empty
    ALTER TABLE audit_record RENAME TO audit_record_until_v040;
    ALTER INDEX audit_record_pkey RENAME TO audit_record_until_v040_pkey;
    ALTER INDEX idx_bal_audit_entity RENAME TO idx_bal_audit_entity_until_v040;
    CREATE TABLE audit_record (
        id              TEXT NOT NULL,
        entity_type     TEXT NOT NULL,
        entity_id       TEXT NOT NULL,
        action          TEXT NOT NULL,
        actor           TEXT NOT NULL,
        before_snapshot JSONB,
        after_snapshot  JSONB,
        ai_advisory_ref TEXT,
        recorded_at     TIMESTAMPTZ NOT NULL DEFAULT now(),
        PRIMARY KEY (recorded_at, id) -- PostgreSQL wants the day in it; the sequence keeps `id` unique
    ) PARTITION BY RANGE (recorded_at);
    CREATE INDEX idx_bal_audit_entity ON audit_record (entity_type, entity_id);
    CREATE TABLE audit_record_default PARTITION OF audit_record DEFAULT;
    IF v_until IS NULL THEN
        DROP TABLE audit_record_until_v040;
    ELSE
        ALTER TABLE audit_record_until_v040 DROP CONSTRAINT audit_record_until_v040_pkey;
        EXECUTE format('ALTER TABLE audit_record ATTACH PARTITION audit_record_until_v040 '
                       'FOR VALUES FROM (%L) TO (%L)', '2000-01-01', v_until);
    END IF;
    PERFORM partman.create_parent(
        p_parent_table    => 'balance_mgmt.audit_record',
        p_control         => 'recorded_at',
        p_interval        => '1 day',
        p_type            => 'range',
        p_premake         => 7,
        p_default_table   => false, -- it is there already
        p_start_partition => greatest(v_until, current_date)::text,
        p_jobmon          => false);
END $$;
