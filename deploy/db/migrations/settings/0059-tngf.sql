-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA tngf;
CREATE TABLE tngf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    metrics_bind_address text,
    tngf_id bigint,
    node_name text,
    mcc text,
    mnc text,
    amf_hosts_set boolean NOT NULL DEFAULT false,
    amf_port bigint,
    amf_reconnect_seconds bigint,
    supported_areas_set boolean NOT NULL DEFAULT false,
    ike_address text,
    ike_identity text,
    ike_algorithms_set boolean NOT NULL DEFAULT false,
    esp_algorithms_set boolean NOT NULL DEFAULT false,
    narrow_traffic_selectors boolean,
    gre_protocol_type boolean,
    radius_bind_address text,
    radius_port bigint,
    access_points_set boolean NOT NULL DEFAULT false,
    inner_network text,
    inner_interface text,
    nas_tcp_port bigint,
    n3_address text,
    receive_buffer_kilobytes bigint,
    max_phones bigint,
    cookie_threshold bigint,
    retransmit_ms bigint,
    retransmissions bigint,
    establishment_seconds bigint,
    liveness_seconds bigint
);
CREATE TABLE tngf.amf_hosts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.supported_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    tac text,
    slices_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.supported_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.ike_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    prf_set boolean NOT NULL DEFAULT false,
    groups_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tngf.encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.prf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.ike_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.esp_algorithms (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    encryption_set boolean NOT NULL DEFAULT false,
    integrity_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE tngf.esp_algorithms_encryption (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.esp_algorithms_integrity (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.esp_algorithms(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE tngf.access_points (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES tngf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    address text,
    secret_path text,
    UNIQUE (parent_id, position)
);
