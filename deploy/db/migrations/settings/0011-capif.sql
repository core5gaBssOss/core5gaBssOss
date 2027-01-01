-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA capif;
CREATE TABLE capif.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    onboarding_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    api_root text NOT NULL,
    onboarding_api_root text NOT NULL,
    ccf_id text NOT NULL,
    redis_url text NOT NULL,
    trust_bundle_path text NOT NULL,
    ccf_ca_cert_path text NOT NULL,
    ccf_ca_key_path text NOT NULL,
    regsec_kek_file text NOT NULL,
    credential_issuers_set boolean NOT NULL DEFAULT false,
    issued_cert_validity_hours bigint NOT NULL,
    token_private_key_path text NOT NULL,
    token_validity_seconds bigint NOT NULL,
    supported_security_methods_set boolean NOT NULL DEFAULT false,
    max_provider_domains bigint,
    max_api_invokers bigint,
    max_service_apis bigint,
    max_event_subscriptions bigint,
    max_invocation_logs bigint,
    resource_owner_functions_set boolean NOT NULL DEFAULT false,
    operators_set boolean NOT NULL DEFAULT false,
    log_readers_set boolean NOT NULL DEFAULT false,
    peers_set boolean NOT NULL DEFAULT false,
    access_control_policies_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE capif.credential_issuers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    iss text,
    public_key_path text,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.supported_security_methods (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.resource_owner_functions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.operators (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.log_readers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_provider_domain text NOT NULL,
    reads_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.reads (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.log_readers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.peers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ccf_id text NOT NULL,
    base_url text NOT NULL,
    certificate_cn text NOT NULL,
    provider_domain text NOT NULL,
    same_provider boolean NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE capif.access_control_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES capif.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_name text,
    api_invoker_id text,
    allowed_invocations_per_second bigint,
    UNIQUE (parent_id, position)
);
