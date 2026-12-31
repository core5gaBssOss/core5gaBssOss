-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA hss;
CREATE TABLE hss.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    port bigint NOT NULL,
    sbi_bind_address text NOT NULL,
    advertised_ipv4 text NOT NULL,
    metrics_bind_address text NOT NULL,
    nrf_base_url text NOT NULL,
    advertised_fqdn text,
    managed_nf_profile_set boolean NOT NULL DEFAULT false,
    told_parameters_set boolean NOT NULL DEFAULT false,
    self_base_url text NOT NULL,
    oauth2_required boolean,
    store_max_entries bigint NOT NULL,
    store_max_entries_per_consumer bigint NOT NULL,
    repository_data_max_octets bigint NOT NULL,
    hss_group_id text,
    imsi_ranges_set boolean NOT NULL DEFAULT false,
    subscribers_set boolean NOT NULL DEFAULT false,
    ims_private_identity_ranges_set boolean NOT NULL DEFAULT false,
    ims_public_identity_ranges_set boolean NOT NULL DEFAULT false,
    ims_subscriptions_set boolean NOT NULL DEFAULT false,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE hss.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.imsi_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.subscribers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    imsi text NOT NULL,
    k text NOT NULL,
    op text,
    opc text,
    amf text NOT NULL,
    sqn text NOT NULL,
    serving_nodes_set boolean NOT NULL DEFAULT false,
    serving_nodes_mme boolean,
    serving_nodes_sgsn boolean,
    serving_nodes_msc_vlr boolean,
    imei text,
    imeisv text,
    ue_context_in_pgw_data_set boolean NOT NULL DEFAULT false,
    allowed_mtc_providers_set boolean NOT NULL DEFAULT false,
    gba_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ue_context_in_pgw_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    pgw_info_set boolean NOT NULL DEFAULT false,
    emergency_fqdn text,
    emergency_plmn_id_set boolean NOT NULL DEFAULT false,
    emergency_plmn_id_mcc text,
    emergency_plmn_id_mnc text,
    emergency_ip_addr_set boolean NOT NULL DEFAULT false,
    emergency_ip_addr_ipv4_addr text,
    emergency_ip_addr_ipv6_addr text,
    emergency_ip_addr_ipv6_prefix text,
    emergency_registration_time text,
    UNIQUE (parent_id)
);
CREATE TABLE hss.pgw_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ue_context_in_pgw_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    pgw_fqdn text NOT NULL,
    pgw_ip_addr_set boolean NOT NULL DEFAULT false,
    pgw_ip_addr_ipv4_addr text,
    pgw_ip_addr_ipv6_addr text,
    pgw_ip_addr_ipv6_prefix text,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    epdg_ind boolean,
    pcf_id text,
    registration_time text,
    wildcard_ind boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_mtc_providers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.gba (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.subscribers(id) ON DELETE CASCADE,
    impi text NOT NULL,
    msisdn text,
    guss_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.guss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.gba(id) ON DELETE CASCADE,
    bsf_info_set boolean NOT NULL DEFAULT false,
    uss_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.bsf_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.guss(id) ON DELETE CASCADE,
    uicc_type text,
    life_time bigint,
    security_features_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.security_features (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.bsf_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.uss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.guss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    uss_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.uss_uss (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss(id) ON DELETE CASCADE,
    gs_id bigint NOT NULL,
    gs_type bigint NOT NULL,
    ue_ids_set boolean NOT NULL DEFAULT false,
    naf_group text,
    flags_set boolean NOT NULL DEFAULT false,
    key_choice text,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ue_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss_uss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ue_id text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.flags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.uss_uss(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flag bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_private_identity_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_public_identity_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text,
    end_ text,
    pattern text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_subscriptions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    private_identities_set boolean NOT NULL DEFAULT false,
    implicit_registration_sets_set boolean NOT NULL DEFAULT false,
    allowed_visited_networks_set boolean NOT NULL DEFAULT false,
    scscf_selection_assistance_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.private_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    impi text NOT NULL,
    imsi text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.implicit_registration_sets (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identities_set boolean NOT NULL DEFAULT false,
    private_identities_set boolean NOT NULL DEFAULT false,
    profile_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.public_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    position integer NOT NULL,
    impu text NOT NULL,
    barred boolean,
    repository_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.repository_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.public_identities(id) ON DELETE CASCADE,
    position integer NOT NULL,
    service_indication text NOT NULL,
    data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.repository_data(id) ON DELETE CASCADE,
    bootstrap boolean,
    all_applications boolean,
    applications_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.applications (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.implicit_registration_sets_private_identities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.implicit_registration_sets(id) ON DELETE CASCADE,
    ims_service_profiles_set boolean NOT NULL DEFAULT false,
    charging_info_set boolean NOT NULL DEFAULT false,
    charging_info_primary_event_charging_function_name text,
    charging_info_secondary_event_charging_function_name text,
    charging_info_primary_charging_collection_function_name text,
    charging_info_secondary_charging_collection_function_name text,
    service_level_trace_info_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_service_level_trace_info text,
    service_priority_level_list_set boolean NOT NULL DEFAULT false,
    supported_features text,
    max_allowed_simul_reg bigint,
    service_priority_level bigint,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ims_service_profiles (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identifier_list_set boolean NOT NULL DEFAULT false,
    ifcs_set boolean NOT NULL DEFAULT false,
    cn_service_authorization_set boolean NOT NULL DEFAULT false,
    cn_service_authorization_subscribed_media_profile_id bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.public_identifier (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_profiles(id) ON DELETE CASCADE,
    position integer NOT NULL,
    public_identity_set boolean NOT NULL DEFAULT false,
    public_identity_ims_public_id text,
    public_identity_identity_type text,
    public_identity_irs_is_default boolean,
    public_identity_alias_group_id text,
    display_name text,
    ims_service_priority_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_set boolean NOT NULL DEFAULT false,
    service_level_trace_info_service_level_trace_info text,
    barring_indicator boolean,
    wildcarded_impu text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ims_service_priority (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.public_identifier(id) ON DELETE CASCADE,
    service_priority_level_list_set boolean NOT NULL DEFAULT false,
    service_priority_level bigint,
    messaging_priority boolean,
    UNIQUE (parent_id)
);
CREATE TABLE hss.service_priority_level (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_priority(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.ifcs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_service_profiles(id) ON DELETE CASCADE,
    ifc_list_set boolean NOT NULL DEFAULT false,
    cscf_filter_set_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.ifc (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifcs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    priority bigint NOT NULL,
    trigger_set boolean NOT NULL DEFAULT false,
    app_server_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.trigger (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifc(id) ON DELETE CASCADE,
    condition_type text NOT NULL,
    spt_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.spt (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.trigger(id) ON DELETE CASCADE,
    position integer NOT NULL,
    condition_negated boolean NOT NULL,
    spt_group_set boolean NOT NULL DEFAULT false,
    reg_type_set boolean NOT NULL DEFAULT false,
    request_uri text,
    sip_method text,
    sip_header_set boolean NOT NULL DEFAULT false,
    sip_header_header text,
    sip_header_content text,
    session_case text,
    session_description_set boolean NOT NULL DEFAULT false,
    session_description_line text,
    session_description_content text,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.spt_group (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.reg_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.spt(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.app_server (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifc(id) ON DELETE CASCADE,
    as_uri text NOT NULL,
    session_continue boolean,
    service_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.service_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.app_server(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.cscf_filter_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ifcs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.profile_service_priority_level (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.allowed_visited_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.scscf_selection_assistance_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.ims_subscriptions(id) ON DELETE CASCADE,
    scscf_capability_list_set boolean NOT NULL DEFAULT false,
    scscf_names_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.scscf_capability_list (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_selection_assistance_info(id) ON DELETE CASCADE,
    mandatory_capability_list_set boolean NOT NULL DEFAULT false,
    optional_capability_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE hss.mandatory_capability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_capability_list(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.optional_capability (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_capability_list(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE hss.scscf_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES hss.scscf_selection_assistance_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
