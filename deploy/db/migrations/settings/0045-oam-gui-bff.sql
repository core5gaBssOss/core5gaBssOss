-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA oam_gui_bff;
CREATE TABLE oam_gui_bff.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    product_catalog_base_url text NOT NULL,
    provisioning_base_url text NOT NULL,
    chf_base_url text,
    nrf_base_url text NOT NULL,
    static_dir text NOT NULL,
    server_cert_path text NOT NULL,
    server_key_path text NOT NULL,
    operator_ca_path text NOT NULL,
    client_cert_path text NOT NULL,
    client_key_path text NOT NULL,
    service_ca_path text NOT NULL,
    settings_database_name text,
    iam_database_url text NOT NULL,
    iam_db_pool_size bigint NOT NULL,
    audit_chain_key text NOT NULL,
    oidc_set boolean NOT NULL DEFAULT false,
    nf_config_set boolean NOT NULL DEFAULT false
);
CREATE TABLE oam_gui_bff.oidc (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.setting(id) ON DELETE CASCADE,
    issuer text,
    authorization_endpoint text,
    token_endpoint text,
    jwks_uri text,
    end_session_endpoint text,
    client_id text,
    client_secret_file text,
    redirect_uri text,
    post_logout_redirect_uri text,
    idp_ca_path text,
    acr_values text,
    mfa_amr_set boolean NOT NULL DEFAULT false,
    mfa_acr_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE oam_gui_bff.mfa_amr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.oidc(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_gui_bff.mfa_acr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.oidc(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE oam_gui_bff.nf_config (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.setting(id) ON DELETE CASCADE,
    config_dir text,
    schema_dir text,
    editable_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE oam_gui_bff.editable (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES oam_gui_bff.nf_config(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
