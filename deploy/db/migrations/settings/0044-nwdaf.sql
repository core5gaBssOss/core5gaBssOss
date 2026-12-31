-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA nwdaf;
CREATE TABLE nwdaf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    nrf_heartbeat_seconds bigint NOT NULL,
    notification_interval_seconds bigint NOT NULL,
    nf_load_default_nf_types_set boolean NOT NULL DEFAULT false,
    abnormal_sigma_threshold numeric NOT NULL,
    abnormal_large_rate_floor_octets bigint NOT NULL,
    abnormal_session_count_threshold bigint NOT NULL,
    abnormal_max_exception_level bigint NOT NULL,
    abnormal_confidence_full_at_sessions bigint NOT NULL,
    usage_model_set boolean NOT NULL DEFAULT false,
    location_facts_set boolean NOT NULL DEFAULT false,
    strange_use_set boolean NOT NULL DEFAULT false,
    strange_use_enabled boolean,
    strange_use_period_seconds bigint,
    strange_use_min_exception_level bigint,
    energy_static_watts_per_slice numeric NOT NULL,
    energy_joules_per_gigabyte numeric NOT NULL,
    feature_store_host text NOT NULL,
    feature_store_port bigint NOT NULL,
    feature_store_user text NOT NULL,
    feature_store_password text NOT NULL,
    feature_store_database text NOT NULL,
    feature_store_max_rows bigint NOT NULL,
    self_base_url text NOT NULL,
    dccf_base_url text NOT NULL,
    data_collection_set boolean NOT NULL DEFAULT false,
    fetch_buffer_ttl_seconds bigint NOT NULL,
    user_consent_policy text NOT NULL,
    role text NOT NULL,
    mtlf_base_url text NOT NULL,
    adrf_base_url text NOT NULL,
    ml_model_provision_set boolean NOT NULL DEFAULT false,
    mtlf_set boolean NOT NULL DEFAULT false,
    training_set boolean NOT NULL DEFAULT false,
    accuracy_monitoring_set boolean NOT NULL DEFAULT false,
    smf_base_url text,
    dispersion_set boolean NOT NULL DEFAULT false,
    dispersion_fixed_above_percent bigint,
    dispersion_camper_above_percent bigint,
    dispersion_high_above_percent bigint,
    dispersion_low_below_percent bigint,
    signalling_storm_set boolean NOT NULL DEFAULT false,
    sm_congestion_set boolean NOT NULL DEFAULT false,
    sm_congestion_medium_back_off_seconds bigint,
    sm_congestion_high_back_off_seconds bigint,
    oam_pm_base_url text,
    oam_pm_set boolean NOT NULL DEFAULT false,
    oam_cells_set boolean NOT NULL DEFAULT false,
    qos_sustainability_direction text,
    user_data_congestion_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE nwdaf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_load_default_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.usage_model (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    window_seconds bigint NOT NULL,
    refresh_seconds bigint NOT NULL,
    lookback_seconds bigint NOT NULL,
    history_days bigint NOT NULL,
    usage_reporting_mode text NOT NULL CHECK (usage_reporting_mode IN ('cumulative', 'since_last_report')),
    min_samples bigint NOT NULL,
    retrain_seconds bigint NOT NULL,
    training_max_rows bigint NOT NULL,
    accuracy_tolerance numeric NOT NULL,
    accuracy_threshold bigint NOT NULL,
    min_inferences bigint NOT NULL,
    monitored_series bigint NOT NULL,
    abnormal_ratio numeric NOT NULL,
    floor_octets numeric NOT NULL,
    max_reported bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.location_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    still_after_seconds bigint,
    things_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.things (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.location_facts(id) ON DELETE CASCADE,
    position integer NOT NULL,
    supi_prefix text NOT NULL,
    area_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.things(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.data_collection (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    via_dccf boolean,
    nrf_status_nf_types_set boolean NOT NULL DEFAULT false,
    observation_window_seconds bigint,
    slice_quotas_set boolean NOT NULL DEFAULT false,
    nsacf_report_period_seconds bigint,
    max_collected_events bigint,
    holder_heartbeat_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.nrf_status_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.data_collection(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.slice_quotas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.data_collection(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    max_ues bigint,
    max_pdus bigint,
    nsi_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.ml_model_provision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    events_set boolean NOT NULL DEFAULT false,
    nf_types_set boolean NOT NULL DEFAULT false,
    accuracy_threshold bigint,
    holder_heartbeat_seconds bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.events (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.ml_model_provision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.ml_model_provision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.mtlf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    events_set boolean NOT NULL DEFAULT false,
    data_set_id text,
    min_samples bigint,
    accuracy_tolerance numeric,
    check_interval_seconds bigint,
    retrain_min_new_windows bigint,
    retrain_interval_seconds bigint,
    training_lease_seconds bigint,
    accuracy_threshold bigint,
    retrain_cooldown_seconds bigint,
    fl_client_set boolean NOT NULL DEFAULT false,
    fl_server_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.mtlf_events (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.fl_client (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    enabled boolean,
    script text,
    epochs bigint,
    learning_rate numeric,
    accuracy_tolerance numeric,
    default_max_response_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.fl_server (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.mtlf(id) ON DELETE CASCADE,
    enabled boolean,
    aggregate_script text,
    round_grace_seconds bigint,
    repeat_interval_seconds bigint,
    federations_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.federations (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.fl_server(id) ON DELETE CASCADE,
    position integer NOT NULL,
    event text,
    ml_corre_id text,
    rounds bigint,
    min_clients bigint,
    max_res_time_seconds bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.training (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    python text,
    script text,
    workdir text,
    mlflow_tracking_uri text,
    timeout_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.accuracy_monitoring (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    tolerance numeric,
    window_seconds bigint,
    truth_timeout_seconds bigint,
    check_interval_seconds bigint,
    min_inferences bigint,
    default_threshold bigint,
    min_report_interval_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.signalling_storm (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    report_period_seconds bigint,
    threshold_period_seconds bigint,
    requests bigint,
    ue_requests bigint,
    ues bigint,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.oam_pm (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    mns_root text,
    mns_version text,
    jobs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.jobs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_pm(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ioc_name text,
    measurement_category_list_set boolean NOT NULL DEFAULT false,
    granularity_period bigint,
    reporting_period bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.measurement_category (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.jobs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.oam_cells (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dn text,
    ncgi_set boolean NOT NULL DEFAULT false,
    tai_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_cells(id) ON DELETE CASCADE,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.tai (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.oam_cells(id) ON DELETE CASCADE,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.user_data_congestion (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    direction text,
    levels_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.levels (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.user_data_congestion(id) ON DELETE CASCADE,
    position integer NOT NULL,
    level bigint,
    below text,
    UNIQUE (parent_id, position)
);
CREATE TABLE nwdaf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    x1_bind_address text,
    x1_port bigint,
    ne_identifier text,
    network_function_id text,
    interception_point_id text,
    mdf2_host text,
    mdf2_port bigint,
    mdf2_sni text,
    x1_keepalive_p1_seconds bigint,
    x1_keepalive_p2_seconds bigint,
    x1_keepalive_p3_seconds bigint,
    x1_allow_deactivate_all boolean,
    UNIQUE (parent_id)
);
CREATE TABLE nwdaf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES nwdaf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
