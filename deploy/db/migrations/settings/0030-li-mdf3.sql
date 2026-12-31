-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA li_mdf3;
CREATE TABLE li_mdf3.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    x1_port bigint NOT NULL,
    x2x3_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    redis_url text NOT NULL,
    ne_identifier text NOT NULL,
    network_identifier_set boolean NOT NULL DEFAULT false,
    network_identifier_operator_identifier text,
    network_identifier_network_element_identifier text,
    delivery_country_code text,
    authorization_country_code text,
    interception_point_id text,
    x2x3_set boolean NOT NULL DEFAULT false,
    x2x3_bind_address text,
    x2x3_max_pdu_bytes bigint,
    x1_keepalive_set boolean NOT NULL DEFAULT false,
    x1_keepalive_time_p2_seconds bigint,
    x1_keepalive_time_p1_seconds bigint,
    x1_keepalive_time_p3_seconds bigint,
    x1_keepalive_allow_deactivate_all boolean,
    hi3_set boolean NOT NULL DEFAULT false,
    cc_pdu_form text
);
CREATE TABLE li_mdf3.hi3 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_mdf3.setting(id) ON DELETE CASCADE,
    reconnect_interval_seconds bigint,
    keepalive_time1_seconds bigint,
    keepalive_time3_seconds bigint,
    buffer_capacity_bytes bigint,
    sni text,
    UNIQUE (parent_id)
);
