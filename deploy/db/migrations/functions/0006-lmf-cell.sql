-- Written by tools/tables/function_tables.py from function_tables/lmf.json (ADR-1112).
CREATE SCHEMA IF NOT EXISTS lmf;
CREATE TABLE lmf.cell (
    network text NOT NULL,
    cell text NOT NULL,
    name text,
    latitude double precision NOT NULL CHECK (latitude >= -90 AND latitude <= 90),
    longitude double precision NOT NULL CHECK (longitude >= -180 AND longitude <= 180),
    radius_m double precision NOT NULL CHECK (radius_m >= 1 AND radius_m <= 200000),
    revision bigint NOT NULL DEFAULT 1,
    changed_by text NOT NULL DEFAULT '',
    changed_at timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (network, cell)
);
COMMENT ON TABLE lmf.cell IS 'Positions of the cells. Ncgi of TS29571_CommonData.yaml, GeographicalCoordinates and Uncertainty of TS29572_Nlmf_Location.yaml, method CELLID; TS 38.305 (cell ID positioning)';
COMMENT ON COLUMN lmf.cell.network IS 'MCC and MNC of the cell, 5 or 6 digits, for example 99970.';
COMMENT ON COLUMN lmf.cell.cell IS '9 hexadecimal digits in small letters, as the base station sends it, for example 000000010.';
COMMENT ON COLUMN lmf.cell.name IS 'For your own overview, for example the name of the site.';
COMMENT ON COLUMN lmf.cell.latitude IS 'Degrees (WGS 84) of the middle of the area that the cell serves. South is negative.';
COMMENT ON COLUMN lmf.cell.longitude IS 'Degrees (WGS 84) of the middle of the area that the cell serves. West is negative.';
COMMENT ON COLUMN lmf.cell.radius_m IS 'How far the cell reaches from there. It is told as the uncertainty of each position.';
INSERT INTO common.table_version(function, table_name) VALUES ('lmf', 'cell');
GRANT USAGE ON SCHEMA common, lmf TO lmf;
GRANT SELECT ON common.table_version TO lmf;
GRANT SELECT ON lmf.cell TO lmf;
