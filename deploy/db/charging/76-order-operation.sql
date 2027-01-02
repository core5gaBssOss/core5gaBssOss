-- ADR-1084: what an order did to balances, once per order. A purchase is `open` until the customer has the product
-- (then `kept`); without the product it is `undone` and the money is back.
SET search_path TO balance_mgmt;
CREATE TABLE IF NOT EXISTS order_operation (
    order_id   TEXT PRIMARY KEY,
    kind       TEXT NOT NULL CHECK (kind IN ('opening', 'purchase')),
    state      TEXT NOT NULL CHECK (state IN ('open', 'kept', 'undone')),
    attempt    INTEGER NOT NULL DEFAULT 1,
    bucket_id  TEXT NOT NULL,                 -- whose balance: the SUPI
    offering   TEXT,
    paid       NUMERIC(20,6) NOT NULL DEFAULT 0, -- what was taken from the balance
    unit       TEXT,
    starts_at  TIMESTAMPTZ,
    ends_at    TIMESTAMPTZ,
    included   TEXT[] NOT NULL DEFAULT '{}',  -- the balances made for what the product includes
    updated_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS idx_order_operation_open ON order_operation (updated_at) WHERE state = 'open';
