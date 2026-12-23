-- ADR-0862: requests to the balance that may be repeated. The CHF settles a session with an
-- Idempotency-Key and repeats it until it is answered; a repeated one gets the first answer and moves
-- no money. bss/balance-management deletes rows older than 7 days.
SET search_path TO balance_mgmt;
CREATE TABLE IF NOT EXISTS idempotent_request (
    idempotency_key TEXT PRIMARY KEY,
    response        JSONB,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS idx_idempotent_request_created ON idempotent_request (created_at);
