-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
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
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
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
CREATE TABLE smf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE smf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE smf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES smf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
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
