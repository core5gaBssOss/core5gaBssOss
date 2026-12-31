-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA sepp;
CREATE TABLE sepp.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    n32_port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    fqdn text NOT NULL,
    cert_path text,
    key_path text,
    trust_anchors_set boolean NOT NULL DEFAULT false,
    mcc text NOT NULL,
    mnc text NOT NULL,
    allowed_purposes_set boolean NOT NULL DEFAULT false,
    security_capabilities_set boolean NOT NULL DEFAULT false,
    protection_policy_set boolean NOT NULL DEFAULT false,
    handshake_retry_seconds bigint,
    telescopic_table_max bigint,
    topology_key_file text,
    internal_domains_set boolean NOT NULL DEFAULT false,
    partner_requests_per_second bigint,
    peers_set boolean NOT NULL DEFAULT false,
    local_nf_routes_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE sepp.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE sepp.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.trust_anchors (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    roots_set boolean NOT NULL DEFAULT false,
    plmns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.roots (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.trust_anchors(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.trust_anchors(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_purposes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.security_capabilities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.protection_policy (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    api_ie_mapping_list_set boolean NOT NULL DEFAULT false,
    data_type_enc_policy_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE sepp.api_ie_mapping (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.protection_policy(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_signature text,
    api_signature_object_set boolean NOT NULL DEFAULT false,
    api_signature_object_callback_type text,
    api_method text NOT NULL,
    ie_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.ie (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.api_ie_mapping(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ie_loc text NOT NULL,
    ie_type text NOT NULL,
    req_ie text,
    rsp_ie text,
    is_modifiable boolean,
    is_modifiable_by_ipx_set boolean NOT NULL DEFAULT false,
    ancestor_ie text,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.is_modifiable_by_ipx (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.ie(id) ON DELETE CASCADE,
    key text NOT NULL,
    value boolean NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE sepp.data_type_enc_policy (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.protection_policy(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.internal_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.peers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    fqdn text NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    n32_api_root text NOT NULL,
    initiate boolean,
    allowed_services_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.allowed_services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.peers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE sepp.local_nf_routes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES sepp.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
