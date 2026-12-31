-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA li_admf;
CREATE TABLE li_admf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    hi1_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    database_url text NOT NULL,
    db_pool_size bigint NOT NULL,
    public_base_url text NOT NULL,
    endpoint_id_set boolean NOT NULL DEFAULT false,
    endpoint_id_country_code text,
    endpoint_id_unique_identifier text,
    national_profile_set boolean NOT NULL DEFAULT false,
    national_profile_owner text,
    national_profile_version text,
    supported_etsi_versions_set boolean NOT NULL DEFAULT false,
    lea_bindings_set boolean NOT NULL DEFAULT false,
    x1_admf_identifier text,
    x1_version text,
    network_elements_set boolean NOT NULL DEFAULT false,
    poi_identifier_association_events text,
    cc_capable boolean,
    reconcile_interval_seconds bigint,
    retry_interval_seconds bigint,
    maximum_list_records bigint,
    extra_document_content_types_set boolean NOT NULL DEFAULT false,
    keepalive_interval_seconds bigint,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE li_admf.supported_etsi_versions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.lea_bindings (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    peer_cert_cn text,
    country_code text,
    unique_identifier text,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.network_elements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text,
    role text,
    ne_identifier text,
    x1_url text,
    peer_cert_cn text,
    target_elements_set boolean NOT NULL DEFAULT false,
    cc_capable boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.target_elements (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.network_elements(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('supiimsi', 'supinai', 'imsi', 'nai', 'peiImei', 'peiImeisv', 'gpsiMsisdn', 'gpsiNai')),
    UNIQUE (parent_id, position)
);
CREATE TABLE li_admf.extra_document_content_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES li_admf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
