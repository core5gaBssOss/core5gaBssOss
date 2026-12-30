-- ADR-1002: a purse is a shared balance with a purpose. It is filled from its owner's balance, may
-- have an end, and gives back what is left. While `closing` it lets nobody hold more money; it is
-- closed when nothing is held any more. With confirm_by the rest goes to pay_to once every party in
-- it has confirmed, and to the owner otherwise.
SET search_path TO balance_mgmt;
CREATE TABLE IF NOT EXISTS purse (
    bucket_id   TEXT PRIMARY KEY REFERENCES bucket(id) ON DELETE CASCADE,
    owner_id    TEXT NOT NULL REFERENCES bucket(id),
    amount      NUMERIC(20,4) NOT NULL CHECK (amount > 0),
    opened_at   TIMESTAMPTZ NOT NULL DEFAULT now(),
    ends_at     TIMESTAMPTZ,                          -- NULL: until somebody closes it
    closing     BOOLEAN NOT NULL DEFAULT false,
    closed_at   TIMESTAMPTZ,
    rest        NUMERIC(20,4),                        -- what was left, and
    rest_to     TEXT,                                 -- whose balance has it now
    pay_to      TEXT REFERENCES bucket(id),
    confirm_by  TEXT[] NOT NULL DEFAULT '{}',
    confirmed   TEXT[] NOT NULL DEFAULT '{}',
    CHECK (owner_id <> bucket_id AND pay_to IS DISTINCT FROM bucket_id),
    CHECK ((pay_to IS NULL) = (cardinality(confirm_by) = 0))
);
CREATE INDEX IF NOT EXISTS idx_purse_open ON purse (ends_at) WHERE closed_at IS NULL;
