-- ADR-1002: a purse is a shared balance with a purpose. It is filled from its owners' balances in equal parts, may
-- have an end, and gives back what is left. While `closing` it lets nobody hold more money; it is
-- closed when nothing is held any more. With confirm_by the rest goes to pay_to once every party in
-- it has confirmed, and to rest_to otherwise.
SET search_path TO balance_mgmt;
CREATE TABLE IF NOT EXISTS purse (
    bucket_id   TEXT PRIMARY KEY REFERENCES bucket(id) ON DELETE CASCADE,
    owners      TEXT[] NOT NULL CHECK (cardinality(owners) > 0),
    amount      NUMERIC(20,6) NOT NULL CHECK (amount > 0),
    opened_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    ends_at     TIMESTAMPTZ,                          -- NULL: until somebody closes it
    closing     BOOLEAN NOT NULL DEFAULT false,
    closed_at   TIMESTAMPTZ,
    rest_to     TEXT NOT NULL DEFAULT 'owners',       -- owners | members (equal parts) | a balance
    repaid_by   TEXT REFERENCES bucket(id),           -- a loan: who pays back what was used
    pay_to      TEXT REFERENCES bucket(id),
    confirm_by  TEXT[] NOT NULL DEFAULT '{}',
    confirmed   TEXT[] NOT NULL DEFAULT '{}',
    rest        NUMERIC(20,6),                        -- at the end: what was left,
    repaid      NUMERIC(20,6),                        -- what was paid back,
    got         TEXT[],                               -- and who got the rest
    CHECK (bucket_id <> ALL (owners) AND bucket_id <> rest_to AND pay_to IS DISTINCT FROM bucket_id),
    CHECK ((pay_to IS NULL) = (cardinality(confirm_by) = 0))
);
CREATE INDEX IF NOT EXISTS idx_purse_open ON purse (ends_at) WHERE closed_at IS NULL;
