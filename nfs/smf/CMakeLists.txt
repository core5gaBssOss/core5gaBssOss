find_package(redis++ CONFIG REQUIRED)
add_executable(smf src/dl_data_paging.cpp src/congestion.cpp src/li_poi.cpp src/main.cpp src/uuaa.cpp src/nf_profile.cpp src/sm_context_store.cpp src/event_subscription_store.cpp src/ee_relay.cpp src/qos_mon_producer.cpp src/nas_5gsm_codec.cpp src/pfcp_peer.cpp src/told_messages.cpp src/ambr.cpp src/ue_ip_pool.cpp src/upf_pool.cpp src/uplink_classifier.cpp src/vn_groups.cpp src/relay_rules.cpp src/n16.cpp src/offloading.cpp src/neighbor_discovery.cpp src/n4u.cpp src/session_subscription.cpp src/slice_places.cpp src/chf_requests.cpp src/charging_sessions.cpp src/roaming_charging.cpp src/epco.cpp src/edge_discovery.cpp src/edge_dns.cpp src/n2_sm_info.cpp src/downlink_rule.cpp src/handover.cpp src/pcc_flows.cpp src/pdu_session_modification.cpp src/pdu_session_charging_info.cpp)
# ngap_core/ngap_generated: deferred-item closure (docs/CAPABILITY_GAP_ANALYSIS.md task #101, ADR-0092) --
# SMF needs the real NGAP PER codec to decode/encode the PathSwitchRequestTransfer/
# PathSwitchRequestAcknowledgeTransfer transparent containers AMF relays verbatim as n2SmInfo (a
# real, legitimate shared-library dependency, not an NF-private-header violation -- same class of
# reuse nfs/amf/src/ngap_codec.cpp already established for AMF).
target_link_libraries(smf PRIVATE uas_core sbi_core sbi_generated pfcp_core ngap_core ngap_generated nf_config li_core li_poi redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/smf.json.
target_compile_definitions(smf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
