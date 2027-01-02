-- Written by tools/tables/function_tables.py from function_tables/smsf.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS smsf;
CREATE TABLE smsf.message_type (
    name text NOT NULL,
    place bigint NOT NULL CHECK (place >= 1 AND place <= 10000),
    direction text CHECK (direction IN ('from_phone', 'to_phone')),
    number_begins text,
    protocol bigint CHECK (protocol >= 0 AND protocol <= 255),
    message_class text CHECK (message_class IN ('0', '1', '2', '3', 'none')),
    action text NOT NULL CHECK (action IN ('permit', 'refuse')),
    cause text CHECK (cause IN ('8', '21', '50')),
    priority text CHECK (priority IN ('urgent', 'normal', 'low')),
    per_second bigint CHECK (per_second >= 1 AND per_second <= 1000000),
    per_subscriber_minute bigint CHECK (per_subscriber_minute >= 1 AND per_subscriber_minute <= 100000),
    repeats bigint CHECK (repeats >= 1 AND repeats <= 3),
    repeat_after_seconds bigint CHECK (repeat_after_seconds >= 1 AND repeat_after_seconds <= 300),
    report_within_seconds bigint CHECK (report_within_seconds >= 1 AND report_within_seconds <= 600),
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (name)
);
COMMENT ON TABLE smsf.message_type IS 'SMS message types. TS 23.040 9.2.3.9 and 9.2.3.10 (protocol, coding), TS 24.011 5.3.2.2 and 8.2.5.4 (repeats, causes)';
COMMENT ON COLUMN smsf.message_type.name IS 'For example: one-time codes.';
COMMENT ON COLUMN smsf.message_type.place IS 'The type with the lowest number is looked at first.';
COMMENT ON COLUMN smsf.message_type.direction IS 'Not set: both.';
COMMENT ON COLUMN smsf.message_type.number_begins IS 'Of the receiver for an SMS from a phone, of the sender for one to a phone. Without +. Empty: any, also a name instead of a number.';
COMMENT ON COLUMN smsf.message_type.protocol IS 'TP-PID: 0 is an ordinary message, 64 a silent one, 127 is for the SIM. Empty: any.';
COMMENT ON COLUMN smsf.message_type.message_class IS 'From TP-DCS. Not set: any.';
COMMENT ON COLUMN smsf.message_type.action IS 'A refused SMS from a phone is answered with the cause below, one to a phone is refused to the network that sends it.';
COMMENT ON COLUMN smsf.message_type.cause IS 'RP-Cause that the phone is told. Not set: 21.';
COMMENT ON COLUMN smsf.message_type.priority IS 'For SMS to phones. An urgent one may use the places that are kept for urgent ones (setting mt_sms.kept_for_urgent) and is first at a phone that is busy. Low ones get at most half of the places.';
COMMENT ON COLUMN smsf.message_type.per_second IS 'For this type at each running SMSF. The rest is refused as congestion. Empty: no limit.';
COMMENT ON COLUMN smsf.message_type.per_subscriber_minute IS 'Against a phone that sends, or gets, a flood. Empty: no limit.';
COMMENT ON COLUMN smsf.message_type.repeats IS 'How often an SMS to a phone is sent again when the phone does not say that it has it. 1, 2 or 3 (TS 24.011). Empty: as in the setting mt_sms.repeats.';
COMMENT ON COLUMN smsf.message_type.repeat_after_seconds IS 'Empty: as in the setting mt_sms.repeat_after_seconds.';
COMMENT ON COLUMN smsf.message_type.report_within_seconds IS 'Then the SMS counts as not delivered, and the SMS centre sends it later. Empty: as in the setting mt_sms.tr1n_seconds.';
INSERT INTO common.table_version(function, table_name) VALUES ('smsf', 'message_type');
GRANT USAGE ON SCHEMA common, smsf TO smsf;
GRANT SELECT ON common.table_version TO smsf;
GRANT SELECT ON smsf.message_type TO smsf;
