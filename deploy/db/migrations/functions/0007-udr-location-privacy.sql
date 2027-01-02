-- Written by tools/tables/function_tables.py from function_tables/udr.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS udr;
CREATE TABLE udr.location_privacy (
    subscriber text NOT NULL,
    client text NOT NULL DEFAULT '',
    action text NOT NULL CHECK (action IN ('LOCATION_ALLOWED_WITHOUT_NOTIFICATION', 'LOCATION_NOT_ALLOWED')),
    valid_from timestamptz,
    valid_until timestamptz,
    note text,
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (subscriber, client)
);
COMMENT ON TABLE udr.location_privacy IS 'Who may locate a subscriber. LcsPrivacyData, UnrelatedClass, AfExternal and PrivacyCheckRelatedAction of TS29503_Nudm_SDM.yaml; TS 23.273 5.4';
COMMENT ON COLUMN udr.location_privacy.subscriber IS 'imsi-...';
COMMENT ON COLUMN udr.location_privacy.client IS 'Identification as in the table Who may locate phones. Empty: all clients without a row of their own.';
COMMENT ON COLUMN udr.location_privacy.action IS 'Asking the subscriber on the phone each time is not possible yet.';
COMMENT ON COLUMN udr.location_privacy.valid_from IS 'Empty: from now on.';
COMMENT ON COLUMN udr.location_privacy.valid_until IS 'Empty: for always.';
COMMENT ON COLUMN udr.location_privacy.note IS 'For example how the subscriber agreed.';
INSERT INTO common.table_version(function, table_name) VALUES ('udr', 'location_privacy');
GRANT USAGE ON SCHEMA common, udr TO udr;
GRANT SELECT ON common.table_version TO udr;
GRANT SELECT ON udr.location_privacy TO udr;
