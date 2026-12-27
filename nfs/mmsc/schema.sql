-- The MMSC's messages (ADR-0926): its own PostgreSQL. The one copy of this DDL: the mmsc binary
-- embeds this file at build time and applies it at start, and deploy/db/migrations.json (ADR-0762)
-- lists it as migration 0001 of the store `mmsc`. Every statement is idempotent. Never edit it once
-- released: later changes are new files under deploy/db/migrations/mmsc.
CREATE TABLE IF NOT EXISTS mm_message (
    id              TEXT PRIMARY KEY,                    -- the Message-ID
    originator_supi TEXT NOT NULL,
    originator_gpsi TEXT NOT NULL,
    submission      TEXT NOT NULL,                       -- hash of the originator and the M-Send.req
    pdu             BYTEA NOT NULL,                      -- the M-Send.req
    state           TEXT NOT NULL DEFAULT 'asking',      -- 'accepted' once the CHF agreed
    submitted_at    TIMESTAMPTZ NOT NULL,
    available_at    TIMESTAMPTZ NOT NULL,                -- X-Mms-Delivery-Time
    expires_at      TIMESTAMPTZ NOT NULL,
    CONSTRAINT mm_message_state CHECK (state IN ('asking', 'accepted'))
);
-- A client that did not get the answer sends the same M-Send.req again: one message, one charge.
CREATE UNIQUE INDEX IF NOT EXISTS mm_message_submission ON mm_message (submission);
CREATE INDEX IF NOT EXISTS mm_message_expiry ON mm_message (expires_at);

CREATE TABLE IF NOT EXISTS mm_recipient (
    message_id     TEXT NOT NULL REFERENCES mm_message (id) ON DELETE CASCADE,
    recipient_supi TEXT NOT NULL,
    recipient_gpsi TEXT NOT NULL,
    state          TEXT NOT NULL DEFAULT 'waiting',
    PRIMARY KEY (message_id, recipient_supi),
    -- paid: charged, and the client has not acknowledged it; it may fetch the message again.
    CONSTRAINT mm_recipient_state CHECK (state IN ('waiting', 'paid', 'retrieved'))
);
