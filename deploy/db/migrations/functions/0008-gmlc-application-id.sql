-- Written by tools/tables/function_tables.py from function_tables/gmlc.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS gmlc;
CREATE TABLE gmlc.application_id (
    application_id text NOT NULL,
    number text NOT NULL,
    note text,
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (application_id)
);
COMMENT ON TABLE gmlc.application_id IS 'Names of phones in applications. ApplicationlayerId and Gpsi of TS29515_Ngmlc_Location.yaml (PrivacyCheckIdMapping)';
COMMENT ON COLUMN gmlc.application_id.application_id IS 'As the application gives it.';
COMMENT ON COLUMN gmlc.application_id.number IS 'msisdn-... or extid-...@...';
COMMENT ON COLUMN gmlc.application_id.note IS 'For your own overview.';
INSERT INTO common.table_version(function, table_name) VALUES ('gmlc', 'application_id');
GRANT USAGE ON SCHEMA common, gmlc TO gmlc;
GRANT SELECT ON common.table_version TO gmlc;
GRANT SELECT ON gmlc.application_id TO gmlc;
