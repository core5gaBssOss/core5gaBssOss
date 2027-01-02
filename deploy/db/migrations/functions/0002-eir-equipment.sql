-- Written by tools/tables/function_tables.py from function_tables/eir.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS eir;
CREATE TABLE eir.equipment (
    digits text NOT NULL,
    subscriber text NOT NULL DEFAULT '',
    status text NOT NULL CHECK (status IN ('WHITELISTED', 'BLACKLISTED', 'GREYLISTED')),
    reason text CHECK (reason IN ('stolen', 'lost', 'faulty', 'not_approved', 'copied', 'unpaid', 'other')),
    valid_until timestamptz,
    note text,
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (digits, subscriber)
);
COMMENT ON TABLE eir.equipment IS 'Devices. EquipmentStatus of TS29511_N5g-eir_EquipmentIdentityCheck.yaml; the IMEI: TS 23.003 6.2';
COMMENT ON COLUMN eir.equipment.digits IS '8 digits (a model) to 14 digits (one device). The last digit of an IMEI, its check digit, is left out.';
COMMENT ON COLUMN eir.equipment.subscriber IS 'imsi-... Empty: for every subscriber.';
COMMENT ON COLUMN eir.equipment.status IS 'What the network is told when this device registers.';
COMMENT ON COLUMN eir.equipment.reason IS 'Why the row is there.';
COMMENT ON COLUMN eir.equipment.valid_until IS 'Empty: for always. Afterwards the row is as if it were not there.';
COMMENT ON COLUMN eir.equipment.note IS 'For example the number of the police report.';
INSERT INTO common.table_version(function, table_name) VALUES ('eir', 'equipment');
GRANT USAGE ON SCHEMA common, eir TO eir;
GRANT SELECT ON common.table_version TO eir;
GRANT SELECT ON eir.equipment TO eir;
