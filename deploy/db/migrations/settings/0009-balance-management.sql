-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA balance_management;
CREATE TABLE balance_management.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    db_pool_size bigint NOT NULL,
    metrics_bind_address text NOT NULL,
    self_base_url text NOT NULL,
    database_url text NOT NULL,
    purse_end_check_seconds bigint NOT NULL,
    max_tps numeric,
    tps_burst numeric
);
