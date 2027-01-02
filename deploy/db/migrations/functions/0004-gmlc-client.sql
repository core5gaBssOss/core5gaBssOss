-- Written by tools/tables/function_tables.py from function_tables/gmlc.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS gmlc;
CREATE TABLE gmlc.client (
    client text NOT NULL,
    name text,
    kind text NOT NULL CHECK (kind IN ('VALUE_ADDED_SERVICES', 'EMERGENCY_SERVICES', 'PLMN_OPERATOR_SERVICES', 'PLMN_OPERATOR_OM', 'PLMN_OPERATOR_ANONYMOUS_STATISTICS', 'PLMN_OPERATOR_BROADCAST_SERVICES', 'PLMN_OPERATOR_TARGET_MS_SERVICE_SUPPORT')),
    allowed boolean NOT NULL,
    finest_m double precision CHECK (finest_m >= 1 AND finest_m <= 200000),
    per_minute bigint CHECK (per_minute >= 1 AND per_minute <= 100000),
    valid_until timestamptz,
    note text,
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (client)
);
COMMENT ON TABLE gmlc.client IS 'Who may locate phones. ExternalClientType, ExternalClientIdentification and afId of TS29515_Ngmlc_Location.yaml; TS 23.273';
COMMENT ON COLUMN gmlc.client.client IS 'What the client gives as afId or externalClientIdentification.';
COMMENT ON COLUMN gmlc.client.name IS 'For example the name of the company.';
COMMENT ON COLUMN gmlc.client.kind IS 'A request that gives another kind is refused. Emergency services get a position without the consent of the subscriber.';
COMMENT ON COLUMN gmlc.client.allowed IS 'No: every request is refused, and the row stays for later.';
COMMENT ON COLUMN gmlc.client.finest_m IS 'The position is made coarser than this before the client gets it. Empty: as exact as the network knows it.';
COMMENT ON COLUMN gmlc.client.per_minute IS 'Empty: no limit.';
COMMENT ON COLUMN gmlc.client.valid_until IS 'Empty: for always. Afterwards the client is refused.';
COMMENT ON COLUMN gmlc.client.note IS 'For example the number of the contract.';
INSERT INTO common.table_version(function, table_name) VALUES ('gmlc', 'client');
GRANT USAGE ON SCHEMA common, gmlc TO gmlc;
GRANT SELECT ON common.table_version TO gmlc;
GRANT SELECT ON gmlc.client TO gmlc;
