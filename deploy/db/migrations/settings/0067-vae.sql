-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA vae;
CREATE TABLE vae.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    nef_base_url text NOT NULL,
    self_base_url text NOT NULL,
    oauth2_required boolean NOT NULL,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    max_subscriptions bigint NOT NULL,
    consumers_set boolean NOT NULL DEFAULT false,
    v2x_ues_set boolean NOT NULL DEFAULT false,
    service_areas_set boolean NOT NULL DEFAULT false,
    cells_set boolean NOT NULL DEFAULT false,
    v2x_groups_set boolean NOT NULL DEFAULT false,
    v2x_service_addresses_set boolean NOT NULL DEFAULT false,
    vehicle_link_set boolean NOT NULL DEFAULT false,
    vehicle_messages_set boolean NOT NULL DEFAULT false,
    vehicle_messages_port bigint,
    vehicle_messages_timeout_ms bigint,
    vehicle_messages_at_a_time bigint,
    vehicle_messages_report_seconds bigint,
    layer2_groups_set boolean NOT NULL DEFAULT false,
    layer2_groups_first bigint,
    layer2_groups_last bigint,
    pc5_parameters_set boolean NOT NULL DEFAULT false,
    service_levels_set boolean NOT NULL DEFAULT false,
    service_levels_high text,
    service_levels_medium text,
    service_levels_low text,
    qos_allocation_seconds bigint,
    levels_of_automation_set boolean NOT NULL DEFAULT false,
    levels_of_automation_qos_guaranteed text,
    levels_of_automation_qos_not_guaranteed text,
    exposure_charging_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE vae.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE vae.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE vae.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_ues (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.service_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.service_areas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    nr_cell_id text NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.v2x_groups_value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.v2x_groups(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.v2x_service_addresses (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.vehicle_link (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    bind_address text,
    port bigint,
    threads bigint,
    max_connections bigint,
    fqdn text,
    aanf_base_url text,
    context_seconds bigint,
    timeout_ms bigint,
    max_vehicles bigint,
    registration_lifetime_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE vae.pc5_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    plmns_set boolean NOT NULL DEFAULT false,
    layer2_ids_set boolean NOT NULL DEFAULT false,
    radio_parameters_set boolean NOT NULL DEFAULT false,
    area_set boolean NOT NULL DEFAULT false,
    authorized_when_not_served boolean NOT NULL,
    provisioning_policies text,
    valid_hours bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.layer2_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.radio_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.pc5_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.exposure_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    mode text CHECK (mode IN ('PEC', 'IEC')),
    no_answer text CHECK (no_answer IN ('reject', 'allow')),
    rating_group bigint,
    apis_set boolean NOT NULL DEFAULT false,
    charge_set boolean NOT NULL DEFAULT false,
    only_results_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    retry_interval_ms bigint,
    workers bigint,
    max_queued bigint,
    rating_groups_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE vae.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INVOCATION', 'NOTIFICATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.only_results (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.rating_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.exposure_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    ccf_base_url text,
    credential_file text,
    state_dir text,
    ccf_ca_cert_file text,
    trust_bundle text,
    token_public_key text,
    callback_base_url text,
    api_host text,
    api_port bigint,
    apis_set boolean NOT NULL DEFAULT false,
    resource_owner_apis_set boolean NOT NULL DEFAULT false,
    categories_set boolean NOT NULL DEFAULT false,
    shareable boolean,
    share_with_set boolean NOT NULL DEFAULT false,
    refresh_seconds bigint,
    log_interval_ms bigint,
    max_logs bigint,
    UNIQUE (parent_id)
);
CREATE TABLE vae.capif_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE vae.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE vae.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES vae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
