-- The SMSC's store-and-forward queue (ADR-0844): its own PostgreSQL. The one copy of this DDL: the
-- smsc binary embeds this file at build time and applies it at start, and deploy/db/migrations.json
-- (ADR-0762) lists it as migration 0001 of the store `smsc`. Every statement is idempotent. Never
-- edit it once released: later changes are new files under deploy/db/migrations/smsc.
CREATE TABLE IF NOT EXISTS sms_message (
    id               BIGSERIAL PRIMARY KEY,
    originator_supi  TEXT NOT NULL,
    originator_gpsi  TEXT NOT NULL,
    recipient_gpsi   TEXT NOT NULL,
    submit_mr        INTEGER NOT NULL,                  -- the SMS-SUBMIT's TP-MR
    deliver_tpdu     TEXT NOT NULL,                     -- the SMS-DELIVER, hex
    state            TEXT NOT NULL DEFAULT 'pending',
    attempts         INTEGER NOT NULL DEFAULT 0,
    received_at      TIMESTAMPTZ NOT NULL,
    expires_at       TIMESTAMPTZ NOT NULL,              -- TP-VP, bounded by the config
    next_attempt_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    lease_until      TIMESTAMPTZ,                       -- 'sending': claimable again after this
    last_error       TEXT,
    finished_at      TIMESTAMPTZ,
    CONSTRAINT sms_message_state CHECK (state IN ('pending', 'sending', 'delivered', 'failed', 'expired'))
);
CREATE INDEX IF NOT EXISTS sms_message_open ON sms_message (recipient_gpsi, id)
    WHERE state IN ('pending', 'sending');
CREATE INDEX IF NOT EXISTS sms_message_finished ON sms_message (finished_at)
    WHERE state IN ('delivered', 'failed', 'expired');

-- The Nudm_EE subscription the SMS-GMSC holds for a recipient, one per event type (TS 23.540 5.1.5
-- step 11).
CREATE TABLE IF NOT EXISTS sms_alert (
    recipient_gpsi   TEXT NOT NULL,
    event_type       TEXT NOT NULL,
    subscription_uri TEXT NOT NULL,
    created_at       TIMESTAMPTZ NOT NULL DEFAULT now(),
    PRIMARY KEY (recipient_gpsi, event_type)
);
