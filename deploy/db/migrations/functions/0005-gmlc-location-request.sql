-- Written by tools/tables/function_tables.py from function_tables/gmlc.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS gmlc;
CREATE TABLE gmlc.location_request (
    at timestamptz NOT NULL,
    id text NOT NULL,
    client text,
    subscriber text,
    result text NOT NULL CHECK (result IN ('located', 'refused', 'failed')),
    cause text,
    latitude double precision,
    longitude double precision,
    uncertainty_m double precision,
    method text,
    age_minutes bigint,
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (at, id)
);
COMMENT ON TABLE gmlc.location_request IS 'Location requests and positions. LocationData of TS29515_Ngmlc_Location.yaml; causes: TS 29.515 table 6.1.6.3-1';
COMMENT ON COLUMN gmlc.location_request.at IS 'When the request came.';
COMMENT ON COLUMN gmlc.location_request.id IS 'Number of the request.';
COMMENT ON COLUMN gmlc.location_request.client IS 'Identification of the client.';
COMMENT ON COLUMN gmlc.location_request.subscriber IS 'Whose phone: imsi-... or msisdn-...';
COMMENT ON COLUMN gmlc.location_request.result IS 'Refused: the client or the subscriber does not allow it.';
COMMENT ON COLUMN gmlc.location_request.cause IS 'Why there is no position, as the client got it.';
COMMENT ON COLUMN gmlc.location_request.latitude IS 'Degrees (WGS 84), as the client got it.';
COMMENT ON COLUMN gmlc.location_request.longitude IS 'Degrees (WGS 84), as the client got it.';
COMMENT ON COLUMN gmlc.location_request.uncertainty_m IS 'The phone is not further away from there than this.';
COMMENT ON COLUMN gmlc.location_request.method IS 'CELLID: from the cell of the phone.';
COMMENT ON COLUMN gmlc.location_request.age_minutes IS 'How old the position was when the client got it.';
INSERT INTO common.table_version(function, table_name) VALUES ('gmlc', 'location_request');
GRANT USAGE ON SCHEMA common, gmlc TO gmlc;
GRANT SELECT ON common.table_version TO gmlc;
GRANT SELECT, INSERT, UPDATE, DELETE ON gmlc.location_request TO gmlc;
