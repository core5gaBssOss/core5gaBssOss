-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA uae;
CREATE TABLE uae.setting (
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
    max_uavs_per_subscription bigint NOT NULL,
    consumers_set boolean NOT NULL DEFAULT false,
    uav_ids_set boolean NOT NULL DEFAULT false,
    uas_groups_set boolean NOT NULL DEFAULT false,
    cells_set boolean NOT NULL DEFAULT false,
    flight_routes_set boolean NOT NULL DEFAULT false,
    arrival_range_metres bigint NOT NULL,
    drone_link_set boolean NOT NULL DEFAULT false,
    drone_messages_set boolean NOT NULL DEFAULT false,
    exposure_charging_set boolean NOT NULL DEFAULT false,
    capif_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE uae.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.consumers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.uav_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.uas_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.uas_groups(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    nr_cell_id text NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.flight_routes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    step_metres numeric NOT NULL,
    detour_metres numeric NOT NULL,
    longest_flight_metres numeric NOT NULL,
    top_speed_metres_per_second numeric NOT NULL,
    closed_areas_set boolean NOT NULL DEFAULT false,
    coverage_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE uae.closed_areas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.flight_routes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    radius_metres numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.coverage (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.flight_routes(id) ON DELETE CASCADE,
    position integer NOT NULL,
    latitude numeric NOT NULL,
    longitude numeric NOT NULL,
    radius_metres numeric NOT NULL,
    nr_rsrp bigint,
    nr_rsrq bigint,
    packet_loss_rate bigint,
    availability_percent bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.drone_link (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    bind_address text,
    port bigint,
    threads bigint,
    max_connections bigint,
    fqdn text,
    aanf_base_url text,
    context_seconds bigint,
    timeout_ms bigint,
    max_drones bigint,
    registration_max_lifetime_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE uae.drone_messages (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    port bigint,
    timeout_ms bigint,
    at_a_time bigint,
    direct_c2_range_metres bigint,
    follow_registered_drones boolean,
    UNIQUE (parent_id)
);
CREATE TABLE uae.exposure_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE uae.apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INVOCATION', 'NOTIFICATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.only_results (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.rating_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.exposure_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.capif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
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
CREATE TABLE uae.capif_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.resource_owner_apis (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.categories (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE uae.share_with (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.capif(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE uae.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES uae.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
