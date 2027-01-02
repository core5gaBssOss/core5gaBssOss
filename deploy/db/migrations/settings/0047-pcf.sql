-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA pcf;
CREATE TABLE pcf.setting (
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
    scp_base_url text,
    sbi_alternatives_set boolean NOT NULL DEFAULT false,
    udr_base_url text NOT NULL,
    chf_base_url text NOT NULL,
    self_base_url text NOT NULL,
    policy_counter_actions_set boolean NOT NULL DEFAULT false,
    bsf_base_url text,
    bsf_retry_seconds bigint,
    redis_url text,
    redis_mode text CHECK (redis_mode IN ('single', 'cluster')),
    redis_pool_size bigint,
    state_name text,
    oauth2_required boolean,
    amf_base_url text,
    udm_base_url text,
    v2x_pc5_qos_flows_set boolean NOT NULL DEFAULT false,
    pc5_link_aggregate_bit_rate_bps bigint,
    ue_policy_plmn_set boolean NOT NULL DEFAULT false,
    ue_policy_plmn_mcc text,
    ue_policy_plmn_mnc text,
    default_session_ambr_set boolean NOT NULL DEFAULT false,
    default_session_ambr_uplink text,
    default_session_ambr_downlink text,
    dnn_policy_decisions_set boolean NOT NULL DEFAULT false,
    traffic_influence_resync_seconds bigint,
    traffic_influence_policies_set boolean NOT NULL DEFAULT false,
    nwdaf_base_url text,
    analytics_resync_seconds bigint,
    analytics_actions_set boolean NOT NULL DEFAULT false,
    media_component_policies_set boolean NOT NULL DEFAULT false,
    qos_reference_policies_set boolean NOT NULL DEFAULT false,
    background_data_set boolean NOT NULL DEFAULT false,
    charging_facts_set boolean NOT NULL DEFAULT false,
    access_policies_set boolean NOT NULL DEFAULT false,
    home_plmns_set boolean NOT NULL DEFAULT false,
    sepp_base_url text,
    sepp_certificate_names_set boolean NOT NULL DEFAULT false,
    partner_networks_set boolean NOT NULL DEFAULT false,
    inter_plmn_fqdn text,
    mbs_qualities_set boolean NOT NULL DEFAULT false,
    mbs_session_max_mbit_per_s numeric,
    max_tps numeric,
    tps_burst numeric
);
CREATE TABLE pcf.managed_nf_profile (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    nf_instance_name text,
    allowed_nf_types_set boolean NOT NULL DEFAULT false,
    allowed_nf_domains_set boolean NOT NULL DEFAULT false,
    allowed_plm_ns_set boolean NOT NULL DEFAULT false,
    allowed_nssa_is_set boolean NOT NULL DEFAULT false,
    nf_set_id_list_set boolean NOT NULL DEFAULT false,
    serving_scope_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.allowed_nf_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('NRF', 'UDM', 'AMF', 'SMF', 'AUSF', 'NEF', 'PCF', 'SMSF', 'NSSF', 'UDR', 'LMF', 'GMLC', '5G_EIR', 'SEPP', 'UPF', 'N3IWF', 'AF', 'UDSF', 'DN', 'BSF', 'CHF', 'NWDAF', 'PCSCF', 'CBCF', 'HSS', 'UCMF', 'SOR_AF', 'SPAF', 'MME', 'SCSAS', 'SCEF', 'SCP', 'NSSAAF', 'ICSCF', 'SCSCF', 'DRA', 'IMS_AS', 'AANF', '5G_DDNMF', 'NSACF', 'MFAF', 'EASDF', 'DCCF', 'MB_SMF', 'TSCTSF', 'ADRF', 'GBA_BSF', 'CEF', 'MB_UPF', 'NSWOF', 'PKMF', 'MNPF', 'SMS_GMSC', 'SMS_IWMSC', 'MBSF', 'MBSTF', 'PANF', 'TNGF', 'W_AGF', 'TWIF', 'TSN_AF')),
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_nf_domains (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_plm_ns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text,
    mnc text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.allowed_nssa_is (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    sst bigint,
    sd text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nf_set_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.serving_scope (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.managed_nf_profile(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.told_parameters (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    chf_base_url text NOT NULL,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    rules_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.told_parameters(id) ON DELETE CASCADE,
    position integer NOT NULL,
    operation text NOT NULL,
    parameter text NOT NULL,
    subject text NOT NULL,
    fact text NOT NULL,
    forget_after_minutes bigint,
    first boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sbi_alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    api_root text NOT NULL,
    alternatives_set boolean NOT NULL DEFAULT false,
    answer_timeout_ms bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.alternatives (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sbi_alternatives(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_counter_actions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    policy_counter_id text NOT NULL,
    current_status text NOT NULL,
    sm_policy_decision_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_counter_actions(id) ON DELETE CASCADE,
    sess_rules_set boolean NOT NULL DEFAULT false,
    pcc_rules_set boolean NOT NULL DEFAULT false,
    pcscf_rest_indication boolean,
    qos_decs_set boolean NOT NULL DEFAULT false,
    chg_decs_set boolean NOT NULL DEFAULT false,
    charging_info_set boolean NOT NULL DEFAULT false,
    chf_group_id text,
    traff_cont_decs_set boolean NOT NULL DEFAULT false,
    um_decs_set boolean NOT NULL DEFAULT false,
    qos_chars_set boolean NOT NULL DEFAULT false,
    qos_mon_decs_set boolean NOT NULL DEFAULT false,
    reflective_qo_s_timer bigint,
    conds_set boolean NOT NULL DEFAULT false,
    revalidation_time text,
    offline boolean,
    online boolean,
    offline_ch_only boolean,
    policy_ctrl_req_triggers_set boolean NOT NULL DEFAULT false,
    last_req_rule_data_set boolean NOT NULL DEFAULT false,
    last_req_usage_data_set boolean NOT NULL DEFAULT false,
    pra_infos_set boolean NOT NULL DEFAULT false,
    ipv4_index bigint,
    ipv6_index bigint,
    qos_flow_usage text,
    qos_mon_cap_repo_types_set boolean NOT NULL DEFAULT false,
    rel_cause text,
    supp_feat text,
    tsn_bridge_man_cont_set boolean NOT NULL DEFAULT false,
    tsn_bridge_man_cont_bridge_man_cont text,
    tsn_port_man_cont_dstt_set boolean NOT NULL DEFAULT false,
    tsn_port_man_cont_dstt_port_man_cont text,
    tsn_port_man_cont_dstt_port_num bigint,
    tsn_port_man_cont_nwtts_set boolean NOT NULL DEFAULT false,
    tsc_notif_uri text,
    tsc_notif_corre_id text,
    red_sess_indication boolean,
    ue_pol_cont text,
    slice_usg_ctrl_info_set boolean NOT NULL DEFAULT false,
    slice_usg_ctrl_info_pdu_sess_inactiv_timer bigint,
    vplmn_offload_infos_set boolean NOT NULL DEFAULT false,
    loc_offload_infos_set boolean NOT NULL DEFAULT false,
    vplmn_dl_ambr_set boolean NOT NULL DEFAULT false,
    session_recov_status text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sess_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    auth_sess_ambr_set boolean NOT NULL DEFAULT false,
    auth_sess_ambr_uplink text,
    auth_sess_ambr_downlink text,
    auth_def_qos_set boolean NOT NULL DEFAULT false,
    sess_rule_id text NOT NULL,
    ref_um_data text,
    ref_um_n3g_data text,
    ref_cond_data text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.auth_def_qos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sess_rules(id) ON DELETE CASCADE,
    n5qi bigint,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    ext_max_data_burst_vol bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.pcc_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    flow_infos_set boolean NOT NULL DEFAULT false,
    app_id text,
    app_descriptor text,
    cont_ver bigint,
    proto_desc_dl_set boolean NOT NULL DEFAULT false,
    proto_desc_ul_set boolean NOT NULL DEFAULT false,
    pcc_rule_id text NOT NULL,
    precedence bigint,
    af_sig_protocol text,
    app_reloc boolean,
    eas_redis_ind boolean,
    ref_qos_data_set boolean NOT NULL DEFAULT false,
    ref_alt_qos_params_set boolean NOT NULL DEFAULT false,
    ref_tc_data_set boolean NOT NULL DEFAULT false,
    ref_chg_data_set boolean NOT NULL DEFAULT false,
    ref_chg_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_um_data_set boolean NOT NULL DEFAULT false,
    ref_um_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_cond_data text,
    ref_qos_mon_set boolean NOT NULL DEFAULT false,
    addr_preser_ind boolean,
    tscai_input_dl_set boolean NOT NULL DEFAULT false,
    tscai_input_ul_set boolean NOT NULL DEFAULT false,
    tscai_time_dom bigint,
    cap_bat_adaptation boolean,
    dd_notif_ctrl_set boolean NOT NULL DEFAULT false,
    dd_notif_ctrl2_set boolean NOT NULL DEFAULT false,
    dis_ue_notif boolean,
    pack_filt_all_prec bigint,
    nsc_supp_feats_set boolean NOT NULL DEFAULT false,
    call_info_set boolean NOT NULL DEFAULT false,
    traff_para_data_set boolean NOT NULL DEFAULT false,
    multi_modal_id text,
    exp_tran_ind boolean,
    ul_br_rec_ind boolean,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.flow_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flow_description text,
    eth_flow_description_set boolean NOT NULL DEFAULT false,
    pack_filt_id text,
    packet_filter_usage boolean,
    tos_traffic_class text,
    spi text,
    flow_label text,
    flow_direction text,
    mpx_media_ul_infos_set boolean NOT NULL DEFAULT false,
    mpx_media_dl_infos_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.eth_flow_description (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    dest_mac_addr text,
    eth_type text NOT NULL,
    f_desc text,
    f_dir text,
    source_mac_addr text,
    vlan_tags_set boolean NOT NULL DEFAULT false,
    src_mac_addr_end text,
    dest_mac_addr_end text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.vlan_tags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eth_flow_description(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.mpx_media_ul_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.mpx_media_dl_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.proto_desc_ul_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.proto_desc_ul_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.proto_desc_ul_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.proto_desc_ul_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_alt_qos_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_tc_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_chg_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_chg_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_um_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_um_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_qos_mon (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_dl(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tscai_input_ul_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.dd_notif_ctrl2_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dd_notif_ctrl2_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nsc_supp_feats (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.call_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    calling_party_addrs_set boolean NOT NULL DEFAULT false,
    callee_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.calling_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.call_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.callee_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.call_info(id) ON DELETE CASCADE,
    called_party_addr text,
    request_party_addrs_set boolean NOT NULL DEFAULT false,
    called_assert_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.request_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.called_assert_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_para_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pcc_rules(id) ON DELETE CASCADE,
    period_ul bigint,
    period_dl bigint,
    req_traffic_paras_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    dl_n6_jitter_thr bigint,
    rep_period bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.req_traffic_paras (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qos_id text NOT NULL,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.chg_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    chg_id text NOT NULL,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.charging_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    primary_chf_address text NOT NULL,
    secondary_chf_address text,
    primary_chf_set_id text,
    primary_chf_instance_id text,
    secondary_chf_set_id text,
    secondary_chf_instance_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.traff_cont_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    tc_id text NOT NULL,
    l4s_ind text,
    flow_status text,
    redirect_info_set boolean NOT NULL DEFAULT false,
    redirect_info_redirect_enabled boolean,
    redirect_info_redirect_address_type text,
    redirect_info_redirect_server_address text,
    add_redirect_info_set boolean NOT NULL DEFAULT false,
    mute_notif boolean,
    traffic_steering_pol_id_dl text,
    traffic_steering_pol_id_ul text,
    metadata text,
    route_to_locs_set boolean NOT NULL DEFAULT false,
    max_allowed_up_lat bigint,
    eas_ip_replace_infos_set boolean NOT NULL DEFAULT false,
    traff_corre_ind boolean,
    tfc_corre_info_set boolean NOT NULL DEFAULT false,
    sim_conn_ind boolean,
    sim_conn_term bigint,
    n6_delay_ind boolean,
    up_path_chg_event_set boolean NOT NULL DEFAULT false,
    up_path_chg_event_notification_uri text,
    up_path_chg_event_notif_corre_id text,
    up_path_chg_event_dnai_chg_type text,
    up_path_chg_event_af_ack_ind boolean,
    outcome_event_set boolean NOT NULL DEFAULT false,
    outcome_event_notification_uri text,
    outcome_event_notif_corre_id text,
    sim_conn_fail_event_set boolean NOT NULL DEFAULT false,
    sim_conn_fail_event_notification_uri text,
    sim_conn_fail_event_notif_corre_id text,
    steer_fun text,
    trans_mode text,
    steer_mode_dl_set boolean NOT NULL DEFAULT false,
    steer_mode_ul_set boolean NOT NULL DEFAULT false,
    mul_acc_ctrl text,
    cand_dnai_ind boolean,
    dat_end_mark_ind boolean,
    dat_burst_size_ind boolean,
    timeto_next_burst_ind boolean,
    payload_hdr_req_set boolean NOT NULL DEFAULT false,
    on_path_n6_sig_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.add_redirect_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    redirect_enabled boolean,
    redirect_address_type text,
    redirect_server_address text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.route_to_locs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    route_info_set boolean NOT NULL DEFAULT false,
    route_info_ipv4_addr text,
    route_info_ipv6_addr text,
    route_info_port_number bigint,
    route_prof_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.eas_ip_replace_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    source_set boolean NOT NULL DEFAULT false,
    target_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.source (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.target (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.tfc_corre_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    corr_type text,
    tfc_corr_id text,
    com_eas_ipv4_addr text,
    com_eas_ipv6_addr text,
    fqdn_range_set boolean NOT NULL DEFAULT false,
    notif_uri text,
    notif_corr_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.fqdn_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.tfc_corre_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_range(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.steer_mode_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.steer_mode_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.payload_hdr_req (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    h_detection_reference text NOT NULL,
    h_detection_supp_info text,
    notif_uri text,
    notif_id text,
    sp_val_set boolean NOT NULL DEFAULT false,
    temp_vals_set boolean NOT NULL DEFAULT false,
    h_hndlg_ul_set boolean NOT NULL DEFAULT false,
    h_hndlg_dl_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sp_val (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    presence_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.presence_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sp_val(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.temp_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start_time text,
    stop_time text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_ul(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.h_hndlg_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_dl_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.h_hndlg_dl_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.h_hndlg_dl(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.on_path_n6_sig_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traff_cont_decs(id) ON DELETE CASCADE,
    on_path_n6_method text NOT NULL,
    as_proxy_addr_set boolean NOT NULL DEFAULT false,
    as_proxy_addr_ipv4_addr text,
    as_proxy_addr_ipv6_addr text,
    as_proxy_addr_ipv6_prefix text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.um_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    um_id text NOT NULL,
    volume_threshold bigint,
    volume_threshold_uplink bigint,
    volume_threshold_downlink bigint,
    time_threshold bigint,
    monitoring_time text,
    next_vol_threshold bigint,
    next_vol_threshold_uplink bigint,
    next_vol_threshold_downlink bigint,
    next_time_threshold bigint,
    inactivity_time bigint,
    ex_usage_pcc_rule_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.ex_usage_pcc_rule_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.um_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_chars (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    n5qi bigint NOT NULL,
    resource_type text NOT NULL,
    priority_level bigint NOT NULL,
    packet_delay_budget bigint NOT NULL,
    packet_error_rate text NOT NULL,
    averaging_window bigint,
    max_data_burst_vol bigint,
    ext_max_data_burst_vol bigint,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.qos_mon_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qm_id text NOT NULL,
    qos_mon_param_type text,
    req_qos_mon_params_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    rep_thresh_dl bigint,
    rep_thresh_ul bigint,
    rep_thresh_rp bigint,
    con_thresh_dl bigint,
    con_thresh_ul bigint,
    wait_time bigint,
    rep_period bigint,
    notify_uri text,
    notify_corre_id text,
    direct_notif_ind boolean,
    avrg_wndw bigint,
    rep_thresh_dat_rate_ul text,
    rep_thresh_dat_rate_dl text,
    avl_bitrate_ul_thrs_set boolean NOT NULL DEFAULT false,
    avl_bitrate_dl_thrs_set boolean NOT NULL DEFAULT false,
    data_coll_app_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.req_qos_mon_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_mon_decs_rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.avl_bitrate_ul_thrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.avl_bitrate_dl_thrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_mon_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.conds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    cond_id text NOT NULL,
    activation_time text,
    deactivation_time text,
    access_type text CHECK (access_type IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    rat_type text CHECK (rat_type IN ('NR', 'EUTRA', 'WLAN', 'VIRTUAL', 'NBIOT', 'WIRELINE', 'WIRELINE_CABLE', 'WIRELINE_BBF', 'LTE-M', 'NR_U', 'EUTRA_U', 'TRUSTED_N3GA', 'TRUSTED_WLAN', 'UTRA', 'GERA', 'NR_LEO', 'NR_MEO', 'NR_GEO', 'NR_OTHER_SAT', 'NR_REDCAP', 'WB_E_UTRAN_LEO', 'WB_E_UTRAN_MEO', 'WB_E_UTRAN_GEO', 'WB_E_UTRAN_OTHERSAT', 'NB_IOT_LEO', 'NB_IOT_MEO', 'NB_IOT_GEO', 'NB_IOT_OTHERSAT', 'LTE_M_LEO', 'LTE_M_MEO', 'LTE_M_GEO', 'LTE_M_OTHERSAT', 'NR_EREDCAP', '{''HSPA_EVOLUTION        - type'': ''string''}')),
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.policy_ctrl_req_triggers (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.last_req_rule_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ref_pcc_rule_ids_set boolean NOT NULL DEFAULT false,
    req_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ref_pcc_rule_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_rule_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.req_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_rule_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.last_req_usage_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    ref_um_ids_set boolean NOT NULL DEFAULT false,
    all_um_ids boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ref_um_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.last_req_usage_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.pra_infos_tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pra_infos_globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.pra_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_mon_cap_repo_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.tsn_port_man_cont_nwtts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    port_man_cont text NOT NULL,
    port_num bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.vplmn_offload_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    offload_identifier text,
    vplmn_id_set boolean NOT NULL DEFAULT false,
    vplmn_id_mcc text,
    vplmn_id_mnc text,
    allowed_traffic boolean,
    ipv4_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv4_addr_masks_set boolean NOT NULL DEFAULT false,
    ipv6_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv6_prefix_ranges_set boolean NOT NULL DEFAULT false,
    fqdn_list_set boolean NOT NULL DEFAULT false,
    fqdn_patterns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv4_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv4_addr_masks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv6_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ipv6_prefix_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn_patterns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.vplmn_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.fqdn_patterns_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_patterns(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_patterns_string_matching_rule_string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.fqdn_patterns_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    position integer NOT NULL,
    offload_identifier text,
    allowed_traffic boolean,
    ipv4_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv4_addr_masks_set boolean NOT NULL DEFAULT false,
    ipv6_address_ranges_set boolean NOT NULL DEFAULT false,
    ipv6_prefix_ranges_set boolean NOT NULL DEFAULT false,
    fqdn_list_set boolean NOT NULL DEFAULT false,
    fqdn_patterns_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv4_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv4_addr_masks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv6_address_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_ipv6_prefix_ranges (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start text NOT NULL,
    end_ text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn_patterns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.loc_offload_infos_fqdn_patterns_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos_fqdn_patterns(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.atterns_string_matching_rule_string_matching_conditions_2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.loc_offload_infos_fqdn_patterns_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.vplmn_dl_ambr (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision(id) ON DELETE CASCADE,
    vplmn_id_set boolean NOT NULL DEFAULT false,
    vplmn_id_mcc text,
    vplmn_id_mnc text,
    session_dl_ambr text NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.v2x_pc5_qos_flows (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    pqi bigint NOT NULL,
    gfbr_bps bigint,
    mfbr_bps bigint,
    range_m bigint CHECK (range_m IN (50, 80, 180, 200, 350, 400, 500, 700, 1000)),
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    sm_policy_decision_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions(id) ON DELETE CASCADE,
    pcc_rules_set boolean NOT NULL DEFAULT false,
    qos_decs_set boolean NOT NULL DEFAULT false,
    chg_decs_set boolean NOT NULL DEFAULT false,
    traff_cont_decs_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    flow_infos_set boolean NOT NULL DEFAULT false,
    app_id text,
    app_descriptor text,
    cont_ver bigint,
    proto_desc_dl_set boolean NOT NULL DEFAULT false,
    proto_desc_ul_set boolean NOT NULL DEFAULT false,
    pcc_rule_id text NOT NULL,
    precedence bigint,
    af_sig_protocol text,
    app_reloc boolean,
    eas_redis_ind boolean,
    ref_qos_data_set boolean NOT NULL DEFAULT false,
    ref_alt_qos_params_set boolean NOT NULL DEFAULT false,
    ref_tc_data_set boolean NOT NULL DEFAULT false,
    ref_chg_data_set boolean NOT NULL DEFAULT false,
    ref_chg_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_um_data_set boolean NOT NULL DEFAULT false,
    ref_um_n3g_data_set boolean NOT NULL DEFAULT false,
    ref_cond_data text,
    ref_qos_mon_set boolean NOT NULL DEFAULT false,
    addr_preser_ind boolean,
    tscai_input_dl_set boolean NOT NULL DEFAULT false,
    tscai_input_ul_set boolean NOT NULL DEFAULT false,
    tscai_time_dom bigint,
    cap_bat_adaptation boolean,
    dd_notif_ctrl_set boolean NOT NULL DEFAULT false,
    dd_notif_ctrl2_set boolean NOT NULL DEFAULT false,
    dis_ue_notif boolean,
    pack_filt_all_prec bigint,
    nsc_supp_feats_set boolean NOT NULL DEFAULT false,
    call_info_set boolean NOT NULL DEFAULT false,
    traff_para_data_set boolean NOT NULL DEFAULT false,
    multi_modal_id text,
    exp_tran_ind boolean,
    ul_br_rec_ind boolean,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    flow_description text,
    eth_flow_description_set boolean NOT NULL DEFAULT false,
    pack_filt_id text,
    packet_filter_usage boolean,
    tos_traffic_class text,
    spi text,
    flow_label text,
    flow_direction text,
    mpx_media_ul_infos_set boolean NOT NULL DEFAULT false,
    mpx_media_dl_infos_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_pcc_rules_flow_infos_eth_flow_description (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    dest_mac_addr text,
    eth_type text NOT NULL,
    f_desc text,
    f_dir text,
    source_mac_addr text,
    vlan_tags_set boolean NOT NULL DEFAULT false,
    src_mac_addr_end text,
    dest_mac_addr_end text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cision_pcc_rules_flow_infos_eth_flow_description_vlan_tags (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_flow_infos_eth_flow_description(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_flow_infos_mpx_media_ul_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_flow_infos_mpx_media_dl_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.n_policy_decisions_sm_policy_decision_pcc_rules_flow_infos(id) ON DELETE CASCADE,
    position integer NOT NULL,
    ssrc_id bigint,
    payload_type bigint,
    identification_tag text,
    rtp_sdes_hdr_ext_id bigint,
    rtcp_packet_type bigint,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_proto_desc_dl_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.y_decision_pcc_rules_proto_desc_dl_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_proto_desc_dl_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pcc_rules_proto_desc_dl_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.m_policy_decision_pcc_rules_proto_desc_dl_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    transport_proto text,
    rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    add_rtp_header_ext_info_set boolean NOT NULL DEFAULT false,
    rtp_payload_info_list_set boolean NOT NULL DEFAULT false,
    mri_transfer_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_proto_desc_ul_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.y_decision_pcc_rules_proto_desc_ul_add_rtp_header_ext_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_header_ext_type text,
    rtp_header_ext_id bigint,
    long_format boolean,
    pdu_set_size_active boolean,
    pdu_set_pdu_count_active boolean,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_proto_desc_ul_rtp_payload_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_proto_desc_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    rtp_payload_type_list_set boolean NOT NULL DEFAULT false,
    rtp_payload_format text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.pcc_rules_proto_desc_ul_rtp_payload_info_rtp_payload_type (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.m_policy_decision_pcc_rules_proto_desc_ul_rtp_payload_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_pcc_rules_ref_alt_qos_params (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_tc_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_chg_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cy_decisions_sm_policy_decision_pcc_rules_ref_chg_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_um_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.icy_decisions_sm_policy_decision_pcc_rules_ref_um_n3g_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decisions_sm_policy_decision_pcc_rules_ref_qos_mon (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_dl(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_pcc_rules_tscai_input_dl_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.c_rules_tscai_input_dl_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_dl_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    periodicity bigint,
    burst_arrival_time text,
    sur_time_in_num_msg bigint,
    sur_time_in_time bigint,
    burst_arrival_time_wnd_set boolean NOT NULL DEFAULT false,
    burst_arrival_time_wnd_start_time text,
    burst_arrival_time_wnd_stop_time text,
    periodicity_range_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_tscai_input_ul(id) ON DELETE CASCADE,
    lower_bound bigint,
    upper_bound bigint,
    periodic_vals_set boolean NOT NULL DEFAULT false,
    add_periodic_vals_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.n_pcc_rules_tscai_input_ul_periodicity_range_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.c_rules_tscai_input_ul_periodicity_range_add_periodic_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_pcc_rules_tscai_input_ul_periodicity_range(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.olicy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2 (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    notif_ctrl_inds_set boolean NOT NULL DEFAULT false,
    types_of_notif_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.m_policy_decision_pcc_rules_dd_notif_ctrl2_notif_ctrl_inds (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_dd_notif_ctrl2_types_of_notif (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.licy_decisions_sm_policy_decision_pcc_rules_dd_notif_ctrl2(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.licy_decisions_sm_policy_decision_pcc_rules_nsc_supp_feats (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    key text NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    calling_party_addrs_set boolean NOT NULL DEFAULT false,
    callee_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_pcc_rules_call_info_calling_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.nn_policy_decisions_sm_policy_decision_pcc_rules_call_info(id) ON DELETE CASCADE,
    called_party_addr text,
    request_party_addrs_set boolean NOT NULL DEFAULT false,
    called_assert_ids_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cision_pcc_rules_call_info_callee_info_request_party_addrs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decision_pcc_rules_call_info_callee_info_called_assert_ids (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_pcc_rules_call_info_callee_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_pcc_rules(id) ON DELETE CASCADE,
    period_ul bigint,
    period_dl bigint,
    req_traffic_paras_set boolean NOT NULL DEFAULT false,
    rep_freqs_set boolean NOT NULL DEFAULT false,
    dl_n6_jitter_thr bigint,
    rep_period bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_pcc_rules_traff_para_data_req_traffic_paras (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ons_sm_policy_decision_pcc_rules_traff_para_data_rep_freqs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.icy_decisions_sm_policy_decision_pcc_rules_traff_para_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_qos_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    qos_id text NOT NULL,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_chg_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    chg_id text NOT NULL,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision(id) ON DELETE CASCADE,
    key text NOT NULL,
    tc_id text NOT NULL,
    l4s_ind text,
    flow_status text,
    redirect_info_set boolean NOT NULL DEFAULT false,
    redirect_info_redirect_enabled boolean,
    redirect_info_redirect_address_type text,
    redirect_info_redirect_server_address text,
    add_redirect_info_set boolean NOT NULL DEFAULT false,
    mute_notif boolean,
    traffic_steering_pol_id_dl text,
    traffic_steering_pol_id_ul text,
    metadata text,
    route_to_locs_set boolean NOT NULL DEFAULT false,
    max_allowed_up_lat bigint,
    eas_ip_replace_infos_set boolean NOT NULL DEFAULT false,
    traff_corre_ind boolean,
    tfc_corre_info_set boolean NOT NULL DEFAULT false,
    sim_conn_ind boolean,
    sim_conn_term bigint,
    n6_delay_ind boolean,
    up_path_chg_event_set boolean NOT NULL DEFAULT false,
    up_path_chg_event_notification_uri text,
    up_path_chg_event_notif_corre_id text,
    up_path_chg_event_dnai_chg_type text,
    up_path_chg_event_af_ack_ind boolean,
    outcome_event_set boolean NOT NULL DEFAULT false,
    outcome_event_notification_uri text,
    outcome_event_notif_corre_id text,
    sim_conn_fail_event_set boolean NOT NULL DEFAULT false,
    sim_conn_fail_event_notification_uri text,
    sim_conn_fail_event_notif_corre_id text,
    steer_fun text,
    trans_mode text,
    steer_mode_dl_set boolean NOT NULL DEFAULT false,
    steer_mode_ul_set boolean NOT NULL DEFAULT false,
    mul_acc_ctrl text,
    cand_dnai_ind boolean,
    dat_end_mark_ind boolean,
    dat_burst_size_ind boolean,
    timeto_next_burst_ind boolean,
    payload_hdr_req_set boolean NOT NULL DEFAULT false,
    on_path_n6_sig_info_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.sions_sm_policy_decision_traff_cont_decs_add_redirect_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    redirect_enabled boolean,
    redirect_address_type text,
    redirect_server_address text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_route_to_locs (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnai text NOT NULL,
    route_info_set boolean NOT NULL DEFAULT false,
    route_info_ipv4_addr text,
    route_info_ipv6_addr text,
    route_info_port_number bigint,
    route_prof_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    position integer NOT NULL,
    source_set boolean NOT NULL DEFAULT false,
    target_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.olicy_decision_traff_cont_decs_eas_ip_replace_infos_source (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.olicy_decision_traff_cont_decs_eas_ip_replace_infos_target (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ns_sm_policy_decision_traff_cont_decs_eas_ip_replace_infos(id) ON DELETE CASCADE,
    ip_set boolean NOT NULL DEFAULT false,
    ip_ipv4_addr text,
    ip_ipv6_addr text,
    ip_ipv6_prefix text,
    port bigint NOT NULL,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ecisions_sm_policy_decision_traff_cont_decs_tfc_corre_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    corr_type text,
    tfc_corr_id text,
    com_eas_ipv4_addr text,
    com_eas_ipv6_addr text,
    fqdn_range_set boolean NOT NULL DEFAULT false,
    notif_uri text,
    notif_corr_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_tfc_corre_info_fqdn_range (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ecisions_sm_policy_decision_traff_cont_decs_tfc_corre_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    regex text,
    string_matching_rule_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.f_cont_decs_tfc_corre_info_fqdn_range_string_matching_rule (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_tfc_corre_info_fqdn_range(id) ON DELETE CASCADE,
    string_matching_conditions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.fqdn_range_string_matching_rule_string_matching_conditions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.f_cont_decs_tfc_corre_info_fqdn_range_string_matching_rule(id) ON DELETE CASCADE,
    position integer NOT NULL,
    matching_string text,
    matching_operator text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_steer_mode_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.decisions_sm_policy_decision_traff_cont_decs_steer_mode_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    steer_mode_value text NOT NULL,
    active text CHECK (active IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    standby text,
    n3g_load bigint,
    prio_acc text CHECK (prio_acc IN ('3GPP_ACCESS', 'NON_3GPP_ACCESS')),
    thres_value_set boolean NOT NULL DEFAULT false,
    thres_value_rtt_thres bigint,
    thres_value_plr_thres bigint,
    steer_mode_ind text,
    primary_ text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    h_detection_reference text NOT NULL,
    h_detection_supp_info text,
    notif_uri text,
    notif_id text,
    sp_val_set boolean NOT NULL DEFAULT false,
    temp_vals_set boolean NOT NULL DEFAULT false,
    h_hndlg_ul_set boolean NOT NULL DEFAULT false,
    h_hndlg_dl_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sm_policy_decision_traff_cont_decs_payload_hdr_req_sp_val (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    presence_info_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.sm_policy_decision_traff_cont_decs_payload_hdr_req_sp_val(id) ON DELETE CASCADE,
    key text NOT NULL,
    pra_id text,
    additional_pra_id text,
    presence_state text,
    tracking_area_list_set boolean NOT NULL DEFAULT false,
    ecgi_list_set boolean NOT NULL DEFAULT false,
    ncgi_list_set boolean NOT NULL DEFAULT false,
    global_ran_node_id_list_set boolean NOT NULL DEFAULT false,
    globale_nb_id_list_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, key)
);
CREATE TABLE pcf.nt_decs_payload_hdr_req_sp_val_presence_info_tracking_area (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    tac text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_sp_val_presence_info_ecgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    eutra_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_sp_val_presence_info_ncgi (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    nr_cell_id text NOT NULL,
    nid text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.cs_payload_hdr_req_sp_val_presence_info_global_ran_node_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.nt_decs_payload_hdr_req_sp_val_presence_info_globale_nb_id (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.ision_traff_cont_decs_payload_hdr_req_sp_val_presence_info(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_id_set boolean NOT NULL DEFAULT false,
    plmn_id_mcc text,
    plmn_id_mnc text,
    n3_iwf_id text,
    g_nb_id_set boolean NOT NULL DEFAULT false,
    g_nb_id_bit_length bigint,
    g_nb_id_gnb_value text,
    nge_nb_id text,
    wagf_id text,
    tngf_id text,
    nid text,
    e_nb_id text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_temp_vals (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    start_time text,
    stop_time text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_h_hndlg_ul_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ion_traff_cont_decs_payload_hdr_req_h_hndlg_ul_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_ul(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.cisions_sm_policy_decision_traff_cont_decs_payload_hdr_req(id) ON DELETE CASCADE,
    position integer NOT NULL,
    h_hndlg_ctrl_ref text,
    h_hndlg_action_set boolean NOT NULL DEFAULT false,
    h_info text,
    h_val text,
    h_hndlg_cond text,
    h_hndlg_rep_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.traff_cont_decs_payload_hdr_req_h_hndlg_dl_h_hndlg_action (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.ion_traff_cont_decs_payload_hdr_req_h_hndlg_dl_h_hndlg_rep (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.policy_decision_traff_cont_decs_payload_hdr_req_h_hndlg_dl(id) ON DELETE CASCADE,
    notif_flag boolean,
    rep_sugg_info_set boolean NOT NULL DEFAULT false,
    rep_sugg_info_reporting_urgency text,
    rep_sugg_info_reporting_time_info bigint,
    one_time_ind boolean,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.ons_sm_policy_decision_traff_cont_decs_on_path_n6_sig_info (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.dnn_policy_decisions_sm_policy_decision_traff_cont_decs(id) ON DELETE CASCADE,
    on_path_n6_method text NOT NULL,
    as_proxy_addr_set boolean NOT NULL DEFAULT false,
    as_proxy_addr_ipv4_addr text,
    as_proxy_addr_ipv6_addr text,
    as_proxy_addr_ipv6_prefix text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.traffic_influence_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    s_nssai_set boolean NOT NULL DEFAULT false,
    s_nssai_sst bigint,
    s_nssai_sd text,
    dnais_set boolean NOT NULL DEFAULT false,
    precedence bigint,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnais (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.charging_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.traffic_influence_policies(id) ON DELETE CASCADE,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.analytics_actions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    excep_id text NOT NULL CHECK (excep_id IN ('UNEXPECTED_UE_LOCATION', 'UNEXPECTED_LONG_LIVE_FLOW', 'UNEXPECTED_LARGE_RATE_FLOW', 'UNEXPECTED_WAKEUP', 'SUSPICION_OF_DDOS_ATTACK', 'WRONG_DESTINATION_ADDRESS', 'TOO_FREQUENT_SERVICE_ACCESS', 'UNEXPECTED_RADIO_LINK_FAILURES', 'PING_PONG_ACROSS_CELLS')),
    min_level bigint NOT NULL,
    min_confidence bigint NOT NULL,
    dnns_set boolean NOT NULL DEFAULT false,
    hold_seconds bigint NOT NULL,
    max_session_ambr_set boolean NOT NULL DEFAULT false,
    max_session_ambr_uplink text,
    max_session_ambr_downlink text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.dnns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.analytics_actions(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.media_component_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    med_type text NOT NULL,
    precedence bigint,
    flow_direction text,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.media_component_policies_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.media_component_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    maxbr_ul text,
    maxbr_dl text,
    gbr_ul text,
    gbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    qnc boolean,
    priority_level bigint,
    aver_window bigint,
    max_data_burst_vol bigint,
    reflective_qos boolean,
    sharing_key_dl text,
    sharing_key_ul text,
    max_packet_loss_rate_dl bigint,
    max_packet_loss_rate_ul bigint,
    def_qos_flow_indication boolean,
    ext_max_data_burst_vol bigint,
    packet_delay_budget bigint,
    packet_error_rate text,
    pdu_set_qos_dl_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_dl_pdu_set_delay_budget bigint,
    pdu_set_qos_dl_pdu_set_err_rate text,
    pdu_set_qos_dl_pdu_set_handling_info text,
    pdu_set_qos_ul_set boolean NOT NULL DEFAULT false,
    pdu_set_qos_ul_pdu_set_delay_budget bigint,
    pdu_set_qos_ul_pdu_set_err_rate text,
    pdu_set_qos_ul_pdu_set_handling_info text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.media_component_policies_charging_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.media_component_policies(id) ON DELETE CASCADE,
    metering_method text,
    offline boolean,
    online boolean,
    sdf_handl boolean,
    rating_group bigint,
    reporting_level text,
    service_id bigint,
    sponsor_id text,
    app_svc_prov_id text,
    af_charging_identifier bigint,
    af_charg_id text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.qos_reference_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    qos_reference text,
    precedence bigint,
    flow_direction text,
    qos_data_set boolean NOT NULL DEFAULT false,
    charging_data_set boolean NOT NULL DEFAULT false,
    charging_data_rating_group bigint,
    charging_data_online boolean,
    charging_data_metering_method text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.qos_reference_policies_qos_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.qos_reference_policies(id) ON DELETE CASCADE,
    n5qi bigint,
    gbr_ul text,
    gbr_dl text,
    maxbr_ul text,
    maxbr_dl text,
    arp_set boolean NOT NULL DEFAULT false,
    arp_priority_level bigint,
    arp_preempt_cap text,
    arp_preempt_vuln text,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.background_data (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    utc_offset_minutes bigint,
    most_offers bigint,
    look_every_seconds bigint,
    windows_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.windows (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.background_data(id) ON DELETE CASCADE,
    position integer NOT NULL,
    from_ text NOT NULL,
    to_ text NOT NULL,
    rating_group bigint NOT NULL,
    max_volume_bytes bigint NOT NULL,
    max_bit_rate_dl text,
    max_bit_rate_ul text,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.charging_facts (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    enabled boolean,
    chf_base_url text,
    timeout_ms bigint,
    retry_interval_ms bigint,
    max_queued bigint,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.access_policies (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    default_rfsp bigint NOT NULL,
    sessions_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE pcf.sessions (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.access_policies(id) ON DELETE CASCADE,
    position integer NOT NULL,
    dnn text NOT NULL,
    snssai_set boolean NOT NULL DEFAULT false,
    snssai_sst bigint,
    snssai_sd text,
    rfsp bigint NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.home_plmns (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    mcc text NOT NULL,
    mnc text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.sepp_certificate_names (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.partner_networks (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    plmn_set boolean NOT NULL DEFAULT false,
    plmn_mcc text,
    plmn_mnc text,
    pcf_api_root text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.mbs_qualities (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.setting(id) ON DELETE CASCADE,
    position integer NOT NULL,
    name text NOT NULL,
    media_types_set boolean NOT NULL DEFAULT false,
    five_qi bigint NOT NULL,
    priority bigint NOT NULL,
    guaranteed_mbit_per_s numeric NOT NULL,
    max_mbit_per_s numeric NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE pcf.media_types (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES pcf.mbs_qualities(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL CHECK (value IN ('AUDIO', 'VIDEO', 'DATA', 'APPLICATION', 'CONTROL', 'TEXT', 'MESSAGE', 'OTHER')),
    UNIQUE (parent_id, position)
);
