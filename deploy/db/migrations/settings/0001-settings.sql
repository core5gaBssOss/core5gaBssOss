-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA common;
CREATE TABLE common.node (
    node text PRIMARY KEY,
    component text NOT NULL,
    version bigint NOT NULL,
    changed_by text NOT NULL,
    changed_at_ms bigint NOT NULL,
    delivered_sha256 text NOT NULL -- of the sealed document in etcd that these rows are
);
-- The settings that an operator changed. Their values are in the tables of the function.
CREATE TABLE common.operator_change (
    node text NOT NULL REFERENCES common.node(node) ON DELETE CASCADE,
    path text NOT NULL, -- a JSON pointer
    PRIMARY KEY (node, path)
);
CREATE TABLE common.history (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL,
    version bigint NOT NULL,
    at timestamptz NOT NULL DEFAULT now(),
    changed_by text NOT NULL,
    reason text NOT NULL CHECK (reason IN ('operator', 'program')) -- program: a release brought other settings
);
CREATE INDEX history_node ON common.history (node, id);
CREATE TABLE common.history_change (
    history_id bigint NOT NULL REFERENCES common.history(id) ON DELETE CASCADE,
    path text NOT NULL,
    old_value text, -- JSON; NULL: the setting was not there. Sealed when it is a secret
    new_value text,
    PRIMARY KEY (history_id, path)
);

CREATE SCHEMA amf;
CREATE TABLE amf.setting (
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
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    ausf_base_url text NOT NULL,
    pcf_base_url text NOT NULL,
    smf_base_url text NOT NULL,
    smf_selection text CHECK (smf_selection IN ('configured', 'nrf')),
    nssf_base_url text NOT NULL,
    amf_name text,
    nssf_slices_set boolean NOT NULL DEFAULT false,
    nssf_slices_report_availability boolean,
    nssf_slices_refresh_seconds bigint,
    nssf_slices_ask_at_registration boolean,
    udm_base_url text NOT NULL,
    slice_admission text CHECK (slice_admission IN ('subscription', 'all')),
    default_dnn text,
    keep_ue_contexts boolean,
    state_name text,
    supported_slices_set boolean NOT NULL DEFAULT false,
    nsacf_base_url text NOT NULL,
    smsf_base_url text NOT NULL,
    nssaaf_base_url text NOT NULL,
    slice_authentication_set boolean NOT NULL DEFAULT false,
    nef_base_url text NOT NULL,
    uas_set boolean NOT NULL DEFAULT false,
    aiot_max_sessions bigint NOT NULL,
    ucmf_base_url text NOT NULL,
    radio_capability_ids_set boolean NOT NULL DEFAULT false,
    radio_capability_ids_enabled boolean,
    radio_capability_ids_id_to_gnb boolean,
    radio_capability_ids_timeout_ms bigint,
    radio_capability_ids_max_cached bigint,
    eir_base_url text NOT NULL,
    equipment_check_set boolean NOT NULL DEFAULT false,
    equipment_check_enabled boolean,
    equipment_check_unknown_equipment text CHECK (equipment_check_unknown_equipment IN ('allow', 'reject')),
    equipment_check_no_answer text CHECK (equipment_check_no_answer IN ('allow', 'reject')),
    udm_registration_set boolean NOT NULL DEFAULT false,
    udm_registration_enabled boolean,
    udm_registration_no_answer text CHECK (udm_registration_no_answer IN ('allow', 'reject')),
    udm_registration_timeout_ms bigint,
    udm_registration_t3522_ms bigint,
    reachability_set boolean NOT NULL DEFAULT false,
    context_backup_set boolean NOT NULL DEFAULT false,
    context_transfer_set boolean NOT NULL DEFAULT false,
    context_transfer_enabled boolean,
    context_transfer_timeout_ms bigint,
    registration_charging_set boolean NOT NULL DEFAULT false,
    redis_url text NOT NULL,
    redis_mode text,
    redis_pool_size bigint,
    ngap_bind_address text NOT NULL,
    ngap_bind_port bigint NOT NULL,
    ngap_workers bigint,
    handover_set boolean NOT NULL DEFAULT false,
    handover_source_release_milliseconds bigint,
    amf_region_id bigint NOT NULL,
    amf_set_id bigint NOT NULL,
    amf_pointer bigint NOT NULL,
    ims_voice_over_ps_3gpp boolean,
    li_poi_set boolean NOT NULL DEFAULT false,
    nas_security_set boolean NOT NULL DEFAULT false,
    n26_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    management_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE amf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.supported_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint NOT NULL,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.slice_authentication (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    t3575_ms bigint,
    t3555_ms bigint,
    timeout_ms bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.uas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    services_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    on_failure text CHECK (on_failure IN ('keep_registered', 'deregister')),
    ue_answer_ms bigint,
    t3555_ms bigint,
    retry_seconds bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.uas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.reachability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    t3512_s bigint,
    mobile_reachable_extra_s bigint,
    implicit_deregistration_s bigint,
    non_3gpp_implicit_deregistration_s bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.context_backup (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    udsf_base_url text,
    realm_id text,
    storage_id text,
    kek_file text,
    ttl_seconds bigint,
    timeout_ms bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.registration_charging (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    home_chf_base_urls_set boolean NOT NULL DEFAULT false,
    charge_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    retry_interval_ms bigint,
    workers bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE amf.home_chf_base_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.registration_charging(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE amf.charge (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.registration_charging(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('INITIAL', 'MOBILITY', 'PERIODIC', 'DEREGISTRATION')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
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
CREATE TABLE amf.nas_security (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    ciphering_priority_set boolean NOT NULL DEFAULT false,
    integrity_priority_set boolean NOT NULL DEFAULT false,
    alg_providers_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.ciphering_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NEA0', '128-NEA1', '128-NEA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.integrity_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-NIA1', '128-NIA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.alg_providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.nas_security(id) ON DELETE CASCADE,
    position integer NOT NULL,
    path text NOT NULL,
    sha256 text NOT NULL,
    vectors text,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    bind_address text,
    port bigint,
    advertised_ipv4 text,
    t3_response_ms bigint,
    n3_requests bigint,
    mmes_set boolean NOT NULL DEFAULT false,
    ciphering_priority_set boolean NOT NULL DEFAULT false,
    integrity_priority_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.mmes (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mme_group_id bigint NOT NULL,
    mme_code bigint NOT NULL,
    ipv4 text NOT NULL,
    port bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26_ciphering_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-EEA1', '128-EEA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.n26_integrity_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.n26(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('128-EIA1', '128-EIA2')),
    UNIQUE (parent_id, position)
);
CREATE TABLE amf.management (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.setting(id) ON DELETE CASCADE,
    function_dn text,
    manager_certificate_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE amf.manager_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES amf.management(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);

CREATE SCHEMA chf;
CREATE TABLE chf.setting (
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
    home_plmns_set boolean NOT NULL DEFAULT false,
    visited_networks_set boolean NOT NULL DEFAULT false,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    nrf_base_url text NOT NULL,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    product_catalog_base_url text,
    balance_management_base_url text,
    subscriber_management_base_url text NOT NULL,
    customer_products_set boolean NOT NULL DEFAULT false,
    rating_database_url text NOT NULL,
    idempotency_key_ttl_seconds bigint NOT NULL,
    settlement_retry_seconds bigint,
    sms_session_timeout_seconds bigint,
    credit_session_validity_seconds bigint,
    idempotency_wait_poll_ms bigint NOT NULL,
    idempotency_wait_max_ms bigint NOT NULL,
    idempotency_claim_seconds bigint,
    redis_url text NOT NULL,
    redis_mode text,
    redis_pool_size bigint,
    doris_host text NOT NULL,
    doris_port bigint NOT NULL,
    doris_load_urls_set boolean NOT NULL DEFAULT false,
    doris_user text NOT NULL,
    doris_password text NOT NULL,
    doris_database text NOT NULL,
    cdr_event_bus_brokers text,
    cdr_event_bus_topic text,
    cdr_direct_insert boolean,
    cdr_batch_size bigint,
    cdr_flush_interval_ms bigint,
    cdr_outage_buffer_rows bigint,
    cdr_journal_dir text,
    cdr_event_bus_flush_timeout_ms bigint NOT NULL,
    ai_quota_sizing_enabled boolean NOT NULL,
    ai_quota_multiplier_min numeric NOT NULL,
    ai_quota_multiplier_max numeric NOT NULL,
    quota_model_path text NOT NULL,
    ai_quota_latency_budget_us bigint NOT NULL,
    diameter_port bigint NOT NULL,
    diameter_lanes_per_connection bigint NOT NULL,
    cap_port bigint NOT NULL,
    rating_db_pool_size bigint NOT NULL,
    catalog_snapshot_refresh_interval_seconds bigint,
    usage_settlement_mode text,
    max_volume_grant_megabytes bigint,
    sms_rating_group bigint NOT NULL,
    strange_use_set boolean NOT NULL DEFAULT false,
    policy_counters_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE chf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.visited_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE chf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.customer_products (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    enabled boolean NOT NULL,
    default_offering_ids_set boolean NOT NULL DEFAULT false,
    cache_seconds bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE chf.default_offering_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.customer_products(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.doris_load_urls (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.strange_use (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    hold_seconds bigint,
    quiet_seconds bigint,
    smsc_base_url text,
    answer_yes text,
    answer_no text,
    UNIQUE (parent_id)
);
CREATE TABLE chf.policy_counters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    policy_counter_id text NOT NULL,
    base_status text NOT NULL,
    period text NOT NULL,
    limits_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.limits (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.policy_counters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    spend numeric NOT NULL,
    status text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE chf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES chf.setting(id) ON DELETE CASCADE,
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

CREATE SCHEMA smf;
CREATE TABLE smf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    redis_user text,
    redis_password_file text,
    port bigint NOT NULL,
    upf_pfcp_port bigint NOT NULL,
    upf_heartbeat_seconds bigint,
    require_upf boolean,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    pfcp_bind_address text NOT NULL,
    pfcp_bind_port bigint NOT NULL,
    pfcp_advertised_ipv4 text NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    partner_networks_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    inter_plmn_api_root text,
    nrf_base_url text NOT NULL,
    told_parameters_set boolean NOT NULL DEFAULT false,
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    pcf_base_url text NOT NULL,
    nsacf_base_url text NOT NULL,
    amf_base_url text NOT NULL,
    chf_base_url text NOT NULL,
    udm_base_url text NOT NULL,
    session_admission text CHECK (session_admission IN ('subscription', 'all')),
    up_security_set boolean NOT NULL DEFAULT false,
    qos_mon_interval_seconds bigint,
    charging_update_workers bigint,
    charging_update_queue_bound bigint,
    charging_enabled boolean,
    charging_update_retries bigint,
    charging_retry_seconds bigint,
    quota_threshold_percent bigint,
    no_grant_report_octets bigint,
    no_grant_report_seconds bigint,
    no_quota_retry_seconds bigint,
    usage_reporting_mode text,
    dl_report_workers bigint,
    dl_report_queue_bound bigint,
    usage_inactivity_detection_time_s bigint,
    home_plmns_set boolean NOT NULL DEFAULT false,
    served_slices_set boolean NOT NULL DEFAULT false,
    served_tais_set boolean NOT NULL DEFAULT false,
    ue_ipv4_pools_set boolean NOT NULL DEFAULT false,
    ue_ipv6_prefix_pools_set boolean NOT NULL DEFAULT false,
    vn_groups_set boolean NOT NULL DEFAULT false,
    congestion_control_set boolean NOT NULL DEFAULT false,
    handover_set boolean NOT NULL DEFAULT false,
    handover_indirect_forwarding boolean,
    handover_forwarding_release_milliseconds bigint,
    n4u_set boolean NOT NULL DEFAULT false,
    n4u_bind_address text,
    n4u_advertised_ipv4 text,
    n4u_link_mtu bigint,
    n4u_advertisement_interval_seconds bigint,
    pcscf_set boolean NOT NULL DEFAULT false,
    dns_set boolean NOT NULL DEFAULT false,
    nef_base_url text NOT NULL,
    uas_set boolean NOT NULL DEFAULT false,
    edge_discovery_set boolean NOT NULL DEFAULT false,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    charging_facts_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE smf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    chf_api_root text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.up_security (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text,
    integrity text NOT NULL CHECK (integrity IN ('REQUIRED', 'PREFERRED', 'NOT_NEEDED')),
    confidentiality text NOT NULL CHECK (confidentiality IN ('REQUIRED', 'PREFERRED', 'NOT_NEEDED')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.served_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.served_tais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.ue_ipv4_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.ue_ipv6_prefix_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.vn_groups (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    network_instance text NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    n6 boolean NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.congestion_control (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    sessions_per_minute bigint NOT NULL,
    back_off_seconds_set boolean NOT NULL DEFAULT false,
    back_off_seconds_from_ bigint,
    back_off_seconds_to_ bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.pcscf (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    dnn text,
    ipv4_addresses_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.ipv4_addresses (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.pcscf(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    key text NOT NULL,
    value_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE smf.value (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.dns(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.uas (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    services_set boolean NOT NULL DEFAULT false,
    timeout_ms bigint,
    t3594_ms bigint,
    UNIQUE (parent_id)
);
CREATE TABLE smf.services (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.uas(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.edge_discovery (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    easdf_base_url text,
    dnns_set boolean NOT NULL DEFAULT false,
    sites_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.edge_discovery_dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.edge_discovery(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.sites (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.edge_discovery(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    domains_set boolean NOT NULL DEFAULT false,
    servers_set boolean NOT NULL DEFAULT false,
    dns_servers_set boolean NOT NULL DEFAULT false,
    client_subnet text,
    rating_group bigint NOT NULL,
    five_qi bigint,
    priority_level bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.dns_servers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.sites(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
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
    cc_tf_set boolean NOT NULL DEFAULT false,
    cc_tf_enabled boolean,
    cc_tf_tf_identifier text,
    cc_tf_upf_ne_identifier text,
    cc_tf_upf_x1_url text,
    UNIQUE (parent_id)
);
CREATE TABLE smf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);

CREATE SCHEMA upf;
CREATE TABLE upf.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    pfcp_bind_port bigint NOT NULL,
    pfcp_bind_address text NOT NULL,
    sbi_bind_address text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    told_parameters_set boolean NOT NULL DEFAULT false,
    nf_instance_id text,
    advertised_ipv4 text NOT NULL,
    priority bigint,
    served_slices_set boolean NOT NULL DEFAULT false,
    served_tais_set boolean NOT NULL DEFAULT false,
    usage_reporting_mode text,
    n6_set boolean NOT NULL DEFAULT false,
    n3_bind_address text,
    n3_receive_buffer_kilobytes bigint,
    report_retry_seconds bigint,
    report_retries bigint,
    dl_buffering_set boolean NOT NULL DEFAULT false,
    dl_buffering_packets_per_session bigint,
    dl_buffering_total_megabytes bigint,
    dl_buffering_max_age_seconds bigint,
    dl_buffering_report_again_seconds bigint,
    vn_max_remote_members bigint,
    li_poi_set boolean NOT NULL DEFAULT false,
    oauth2_required boolean,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE upf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE upf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.served_slices (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnns_set boolean NOT NULL DEFAULT false,
    dnais_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.dnais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.served_slices(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.served_tais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.n6 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    mtu bigint,
    ue_pools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE upf.ue_pools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.n6(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE upf.li_poi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES upf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    x1_bind_address text,
    x1_port bigint,
    ne_identifier text,
    network_function_id text,
    interception_point_id text,
    mdf3_host text,
    mdf3_port bigint,
    mdf3_sni text,
    x1_keepalive_p1_seconds bigint,
    x1_keepalive_p2_seconds bigint,
    x1_keepalive_p3_seconds bigint,
    x1_allow_deactivate_all boolean,
    UNIQUE (parent_id)
);
