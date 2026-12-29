-- ADR-0987: how much of a company's shared balance a department and an employee may spend. The company's
-- own limit is the balance itself. An employee's row points to the row of the department.
-- `used` counts what is held and what is spent in the period that began at period_start.
SET search_path TO balance_mgmt;
CREATE TABLE IF NOT EXISTS spending_limit (
    bucket_id    TEXT NOT NULL REFERENCES bucket(id) ON DELETE CASCADE,
    party_id     TEXT NOT NULL,                       -- a SUPI, or the name of a department
    parent_id    TEXT,                                -- the department of an employee
    amount       NUMERIC(20,4) CHECK (amount >= 0),   -- NULL: only the levels above limit
    period       TEXT NOT NULL DEFAULT 'month' CHECK (period IN ('day', 'month', 'none')),
    used         NUMERIC(20,6) NOT NULL DEFAULT 0,
    period_start TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (bucket_id, party_id),
    FOREIGN KEY (bucket_id, parent_id) REFERENCES spending_limit (bucket_id, party_id),
    CHECK (parent_id IS DISTINCT FROM party_id)
);
CREATE INDEX IF NOT EXISTS idx_spending_limit_parent ON spending_limit (bucket_id, parent_id);
