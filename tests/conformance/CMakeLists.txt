find_package(RdKafka CONFIG REQUIRED) # ADR-0355
find_package(GTest CONFIG REQUIRED)
# P4.8/ADR-0074: real ONNX Runtime in-process inference, needed to compile
# nfs/chf/src/ai_inference.cpp directly into this test binary (same precedent as
# nfs/amf/src/nas_codec.cpp / nfs/smf/src/nas_5gsm_codec.cpp below). ONNX::onnx needs
# whole-archive linking -- see nfs/chf/CMakeLists.txt's own comment for the real static-linking
# bug this works around (found via this exact test binary).
find_package(onnxruntime CONFIG REQUIRED)
find_package(ONNX CONFIG REQUIRED)
# libmariadb (ADR-0192): test_cdr_asn1.cpp compiles nfs/chf/src/cdr_asn1.cpp directly, which
# includes cdr_asn1.hpp -> cdr.hpp -> <mysql.h> even though this test binary never constructs a
# real CdrWriter -- same real dependency chf itself needs (see nfs/chf/CMakeLists.txt's own
# comment for why libmariadb, not mariadb-connector-cpp).
find_package(unofficial-libmariadb CONFIG REQUIRED)

add_executable(conformance_tests test_round_trip.cpp test_nas_json.cpp test_smf_congestion.cpp test_settings_tables.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/congestion.cpp test_multipart.cpp test_milenage.cpp test_eap_aka_prime.cpp test_sor_mac.cpp test_akma_kdf_vectors.cpp test_nas_codec.cpp test_nas_security.cpp test_snow3g.cpp test_nas_5gsm_codec.cpp test_pfcp_core.cpp test_pfcp_sdf_filter.cpp test_bss_sid.cpp test_bss_sid_product.cpp test_bss_sid_money_exact.cpp test_diameter_core.cpp test_ss7_core.cpp test_tcap_core.cpp test_ss7_tcap_stack.cpp test_cap_core.cpp test_map_core.cpp test_tbcd_core.cpp test_sms_core.cpp test_smsf_mo_sms.cpp ${CMAKE_SOURCE_DIR}/nfs/smsf/src/sms_procedures.cpp test_smsf_sms_subscription.cpp ${CMAKE_SOURCE_DIR}/nfs/smsf/src/sms_subscription.cpp test_smsf_mt_sms.cpp ${CMAKE_SOURCE_DIR}/nfs/smsf/src/mt_sms.cpp test_tap3_core.cpp test_roaming_interconnect_tap3.cpp test_suci.cpp test_node_config.cpp test_sim_keys.cpp ${CMAKE_SOURCE_DIR}/nfs/udr/src/sim_keys.cpp test_udm_suci.cpp ${CMAKE_SOURCE_DIR}/nfs/udm/src/suci.cpp ${CMAKE_SOURCE_DIR}/nfs/udm/src/af_identifiers.cpp test_aead.cpp test_aiot_core.cpp test_ai_inference.cpp test_cdr_asn1.cpp test_query_params.cpp test_nssf_dtos.cpp test_nssf_selection.cpp ${CMAKE_SOURCE_DIR}/nfs/nssf/src/selection.cpp test_nssf_availability.cpp ${CMAKE_SOURCE_DIR}/nfs/nssf/src/availability.cpp ${CMAKE_SOURCE_DIR}/nfs/nssf/src/target_amf.cpp ${CMAKE_SOURCE_DIR}/nfs/nssf/src/stores.cpp test_bsf_dtos.cpp test_nef_dtos.cpp test_nef_qos_mapping.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/qos_mapping.cpp test_nef_monitoring_mapping.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/monitoring_mapping.cpp test_nef_exposure_charging.cpp ${CMAKE_SOURCE_DIR}/nfs/nssf/src/slice_load.cpp test_akma_af_digest.cpp test_amf_ue_context_transfer.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/ue_context_transfer.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/v2x.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/ue_context_backup.cpp test_tsctsf_producer.cpp ${CMAKE_SOURCE_DIR}/nfs/tsctsf/src/producer.cpp test_udm_session_events.cpp ${CMAKE_SOURCE_DIR}/nfs/udm/src/session_events.cpp test_nef_area_count.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/area_count.cpp test_nsacf_subscription_expiry.cpp ${CMAKE_SOURCE_DIR}/nfs/nsacf/src/stores.cpp test_nsacf_hierarchy.cpp ${CMAKE_SOURCE_DIR}/nfs/nsacf/src/hierarchy.cpp test_nef_slice_status.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/slice_status.cpp test_nef_ambient_iot.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/ambient_iot.cpp test_nef_expiry.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/expiry.cpp test_scp_dtos.cpp test_eir_dtos.cpp test_capif.cpp test_sepp_n32.cpp test_sepp_topology.cpp test_sepp_trust_anchors.cpp test_sbi_authorizer.cpp test_sbi_json_patch.cpp test_sbi_invalid_params.cpp test_sbi_store_quota.cpp test_smsf_dtos.cpp test_gmlc_dtos.cpp test_lmf_dtos.cpp test_nrf_bootstrapping_dtos.cpp test_ausf_upu_dtos.cpp test_lmf_broadcast_dataexposure_dtos.cpp test_rfc3339_datetime.cpp test_smf_ambr.cpp test_pcf_dnn_policy.cpp ${CMAKE_SOURCE_DIR}/nfs/pcf/src/dnn_policy.cpp test_pcf_media_policy.cpp ${CMAKE_SOURCE_DIR}/nfs/pcf/src/media_policy.cpp ${CMAKE_SOURCE_DIR}/nfs/pcf/src/influence.cpp test_pcf_session_binding.cpp ${CMAKE_SOURCE_DIR}/nfs/pcf/src/bsf_bindings.cpp test_bill_run.cpp test_sbi_request_info.cpp test_cdr_event.cpp test_nwdaf_analytics.cpp test_nwdaf_usage_model.cpp test_li_core.cpp test_li_x1.cpp test_li_x1_client.cpp test_li_hi1.cpp test_li_hi2.cpp test_smf_qos_mon.cpp test_smf_ue_ip_pool.cpp test_smf_pdu_session_type.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/ue_ip_pool.cpp test_smf_pcscf_epco.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/epco.cpp test_nwdaf_qos_mon_collect.cpp test_nwdaf_vfl.cpp test_nwdaf_energy_efficiency.cpp test_nwdaf_slice_load.cpp test_nwdaf_ue_mobility.cpp test_nwdaf_network_performance.cpp test_amf_nas_algorithm_selection.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/nas_algorithm_selection.cpp test_equipment_check.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/equipment_check.cpp test_registration_charging.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/registration_charging.cpp test_amf_reachability.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/reachability.cpp test_amf_session_releases.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/session_releases.cpp test_udm_registration.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/udm_registration.cpp ${CMAKE_SOURCE_DIR}/nfs/udm/src/deregistration_notice.cpp ${CMAKE_SOURCE_DIR}/nfs/eir/src/equipment_lists.cpp test_amf_event_exposure.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/event_exposure.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/ambr.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/qos_mon_producer.cpp ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_event_producer.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/analytics.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/qos_mon_collect.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/vfl_subscription_store.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/model_runtime.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/usage_model.cpp test_tmf_error.cpp test_roaming_interconnect_tmf_error.cpp test_subscriber_management_errors.cpp test_balance_management_tmf_error.cpp test_smf_downlink_rule.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/downlink_rule.cpp test_smf_dl_data_paging.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/dl_data_paging.cpp test_smf_ee_relay.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/ee_relay.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/nas_codec.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/nas_5gsm_codec.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/ai_inference.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_asn1.cpp)
target_include_directories(conformance_tests PRIVATE ${CMAKE_SOURCE_DIR}/bss/roaming-interconnect/src)
target_link_libraries(conformance_tests PRIVATE nas_json node_config_store ngap_core ngap_generated exposure_charging akma_af_core balance_management_store GTest::gtest GTest::gtest_main sbi_generated sbi_core tmf_core aka_crypto pfcp_core bss_sid diameter_core ss7_core tcap_core cap_core map_core tbcd_core sms_core tap3_core roaming_interconnect_store li_core sepp_n32 capif_core aiot_core onnxruntime::onnxruntime "$<LINK_LIBRARY:WHOLE_ARCHIVE,ONNX::onnx>" unofficial::libmariadb RdKafka::rdkafka++)
target_include_directories(conformance_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src ${CMAKE_SOURCE_DIR}/nfs/smf/src ${CMAKE_SOURCE_DIR}/nfs/chf/src ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src ${CMAKE_SOURCE_DIR}/nfs/nef/src ${CMAKE_SOURCE_DIR}/nfs/pcf/src)
target_compile_definitions(conformance_tests PRIVATE QUOTA_MODEL_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/test_quota_model.onnx" PCF_CONFIG_FIXTURE_PATH="${CMAKE_SOURCE_DIR}/config/pcf.json")
# ADR-0612: test_tmf_error.cpp reads the TMF640 Error definition from the vendored swagger (so does
# ADR-0616's test_roaming_interconnect_tmf_error.cpp and ADR-0618's
# test_balance_management_tmf_error.cpp).
target_compile_definitions(conformance_tests PRIVATE TMF640_SWAGGER_PATH="${CMAKE_SOURCE_DIR}/specs/tmforum/TMF640-ServiceActivation-v4.0.0.swagger.json")
target_compile_definitions(conformance_tests PRIVATE HI1_EXAMPLES_DIR="${CMAKE_SOURCE_DIR}/specs/etsi/103120/examples/xml")
# ADR-0620: test_subscriber_management_errors.cpp drives bss/subscriber-management/src/api_errors.hpp
# (header-only; its include dir, store.hpp's exceptions and the Account/Subscriber DTOs come from
# subscriber_management_store) and reads the TMF640 Error definition (TMF640_SWAGGER_PATH above).
target_link_libraries(conformance_tests PRIVATE subscriber_management_store)
target_compile_features(conformance_tests PRIVATE cxx_std_23)

set(SBI_CONFORMANCE_SAMPLES_DIR ${CMAKE_CURRENT_BINARY_DIR}/samples)

include(GoogleTest)
gtest_discover_tests(conformance_tests
    PROPERTIES ENVIRONMENT "SBI_CONFORMANCE_SAMPLES_DIR=${SBI_CONFORMANCE_SAMPLES_DIR}"
)

# Structural schema-conformance check against the real OpenAPI YAML, run
# after the C++ round-trip test has written its sample JSON. See
# validate_structural_conformance.py for what this does and does not check.
add_test(
    NAME structural_conformance
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/validate_structural_conformance.py ${SBI_CONFORMANCE_SAMPLES_DIR}
)
set_tests_properties(structural_conformance PROPERTIES
    DEPENDS "RoundTrip.GuamiNestedObjectRoundTrips;RoundTrip.NFTypeUnknownValueRoundTrips"
)

# ADR-0325: every 3GPP API root a server registers must equal its YAML's servers[0].url.
# Ten NEF roots were derived from spec filenames instead and no test could see it, because a
# test that builds its URL from the same constant the server registers is self-consistent by
# construction. This one reads the YAML.
add_test(
    NAME api_root_conformance
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/validate_api_roots.py ${CMAKE_SOURCE_DIR}
)

# ADR-0364: proves the TS 33.128 codec (hidden inside libli_core.so) and the NGAP codec (static,
# 83 colliding type names) coexist in one executable -- the shape the AMF/SMF will have once they
# host an IRI-POI. Its own binary because the link line is the test.
add_executable(test_li_ngap_coexistence test_li_ngap_coexistence.cpp)
target_link_libraries(test_li_ngap_coexistence PRIVATE li_core ngap_generated GTest::gtest GTest::gtest_main)
target_compile_features(test_li_ngap_coexistence PRIVATE cxx_std_23)
gtest_discover_tests(test_li_ngap_coexistence)

# LI increment 4 prerequisite 1: the AMF's NGAP UserLocationInformation -> xiri::Location parser
# (nfs/amf/src/li_location.cpp). Its own binary, same li_core + ngap_generated coexistence link.
add_executable(test_li_amf_location test_li_amf_location.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/li_location.cpp)
target_include_directories(test_li_amf_location PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(test_li_amf_location PRIVATE sbi_generated li_core ngap_core ngap_generated GTest::gtest GTest::gtest_main)
target_compile_features(test_li_amf_location PRIVATE cxx_std_23)
gtest_discover_tests(test_li_amf_location)

# ADR-0659: the NGAP codec against Aligned PER reference bytes from an independent implementation
# (pycrate), so our encoder is no longer only checked by our own decoder. Its own binary: the SMF's
# N2 transfer builder + ngap_core + ngap_generated + gtest.
add_executable(test_ngap_aper_reference test_ngap_aper_reference.cpp test_ngap_aiot.cpp
    test_ngap_broadcast.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/n2_sm_info.cpp)
target_include_directories(test_ngap_aper_reference PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(test_ngap_aper_reference PRIVATE ngap_core ngap_generated GTest::gtest GTest::gtest_main)
target_compile_features(test_ngap_aper_reference PRIVATE cxx_std_23)
gtest_discover_tests(test_ngap_aper_reference)
# ADR-0745 phase 2: the SMF's network-requested PDU session modification messages (N1 command,
# N2 Modify Request Transfer) -- links the NGAP codec, so its own executable like the one above.
add_executable(test_pdu_session_modification test_pdu_session_modification.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/pdu_session_modification.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/pcc_flows.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/nas_5gsm_codec.cpp)
target_include_directories(test_pdu_session_modification PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(test_pdu_session_modification PRIVATE ngap_core ngap_generated pfcp_core sbi_generated sbi_core GTest::gtest GTest::gtest_main)
target_compile_features(test_pdu_session_modification PRIVATE cxx_std_23)
gtest_discover_tests(test_pdu_session_modification)

# ADR-0440: the LI_X1 IdentifierAssociationExtensions gating parse (TS 33.128 table 6.2.2.1.1-1)
# against the combined ETSI + 3GPP X1 schema set. Its own binary: li_core + gtest only, so it
# builds without conformance_tests' heavy link line.
add_executable(test_li_x1_gating test_li_x1_gating.cpp)
target_link_libraries(test_li_x1_gating PRIVATE li_core GTest::gtest GTest::gtest_main)
target_compile_features(test_li_x1_gating PRIVATE cxx_std_23)
gtest_discover_tests(test_li_x1_gating)

# ADR-0619: bss/product-catalog's TMF620 error responses (src/tmf_errors.hpp) against the TM Forum
# Error definition read from the vendored TMF640 swagger. Its own binary: product_catalog_store
# (store.hpp's InvalidRequest/Conflict) + tmf_core + gtest, no database, no network.
add_executable(test_product_catalog_tmf_error test_product_catalog_tmf_error.cpp)
target_link_libraries(test_product_catalog_tmf_error PRIVATE product_catalog_store tmf_core GTest::gtest GTest::gtest_main)
target_compile_definitions(test_product_catalog_tmf_error PRIVATE TMF640_SWAGGER_PATH="${CMAKE_SOURCE_DIR}/specs/tmforum/TMF640-ServiceActivation-v4.0.0.swagger.json")
target_compile_features(test_product_catalog_tmf_error PRIVATE cxx_std_23)
gtest_discover_tests(test_product_catalog_tmf_error)

# ADR-0568: round-trip of the generated TMF640 DTOs (TM Forum swagger, specs/tmforum). Its own
# binary: tmf_generated + gtest only.
add_executable(test_tmf640_dtos test_tmf640_dtos.cpp)
target_link_libraries(test_tmf640_dtos PRIVATE tmf_generated GTest::gtest GTest::gtest_main)
target_compile_features(test_tmf640_dtos PRIVATE cxx_std_23)
gtest_discover_tests(test_tmf640_dtos)

# ADR-0569: TMF640 POST /service validation against the approved ADR-0558 A-rows. Pure checks:
# no database, no network.
add_executable(test_tmf640_service test_tmf640_service.cpp test_provisioning_errors.cpp)
target_link_libraries(test_tmf640_service PRIVATE provisioning_store GTest::gtest GTest::gtest_main)
# ADR-0615: test_provisioning_errors.cpp reads the TMF640 Error definition from the vendored swagger.
target_compile_definitions(test_tmf640_service PRIVATE TMF640_SWAGGER_PATH="${CMAKE_SOURCE_DIR}/specs/tmforum/TMF640-ServiceActivation-v4.0.0.swagger.json")
target_compile_features(test_tmf640_service PRIVATE cxx_std_23)
gtest_discover_tests(test_tmf640_service)

# ADR-0745 phase 1: the SMF's PCC rule -> SDF flow mapping (QoS flow, NAS QoS rule, PFCP PDR with
# SDF Filter, QER, per-rating-group URR) and the F-TEID CHOOSE ID it relies on. Its own binary:
# pcc_flows.cpp + pfcp_core + sbi_generated + gtest.
add_executable(test_smf_pcc_flows test_smf_pcc_flows.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/pcc_flows.cpp)
target_include_directories(test_smf_pcc_flows PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(test_smf_pcc_flows PRIVATE pfcp_core sbi_generated GTest::gtest GTest::gtest_main)
target_compile_features(test_smf_pcc_flows PRIVATE cxx_std_23)
gtest_discover_tests(test_smf_pcc_flows)

# ADR-0823: the SIP layer of the CSCFs -- digest AKA (RFC 3310, RFC 4169), P-Charging-Vector (RFC
# 7315) and the endpoint over real UDP and TCP sockets on loopback. Its own binary: ims_sip + gtest.
add_executable(test_ims_sip test_ims_sip.cpp test_message_parameters.cpp)
target_link_libraries(test_ims_sip PRIVATE ims_sip ngap_core ngap_generated nas_json pfcp_core GTest::gtest GTest::gtest_main)
target_compile_definitions(test_ims_sip PRIVATE
    MESSAGE_PARAMETERS="${CMAKE_SOURCE_DIR}/gui/schema-gen/message-parameters.json")
target_compile_features(test_ims_sip PRIVATE cxx_std_23)
gtest_discover_tests(test_ims_sip)

# ADR-0844: the SMSC's SC / SMS-GMSC logic (nfs/smsc smsc_core), its own executable like
# test_li_x1_gating so conformance_tests does not link the SMSC.
add_executable(smsc_conformance_tests test_smsc.cpp)
target_link_libraries(smsc_conformance_tests PRIVATE smsc_core sms_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(smsc_conformance_tests)

# ADR-0883: indirect communication over the SCP, and application influence on traffic routing.
add_executable(sbi02_tests test_indirect_communication.cpp test_traffic_influence.cpp
    ${CMAKE_SOURCE_DIR}/nfs/scp/src/relay.cpp
    ${CMAKE_SOURCE_DIR}/nfs/udr/src/influence.cpp ${CMAKE_SOURCE_DIR}/nfs/udr/src/service_param.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/influence.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/influence_service.cpp
    test_pcf_analytics.cpp ${CMAKE_SOURCE_DIR}/nfs/pcf/src/analytics.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/stores.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/media_policy.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/influence.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/qos_mapping.cpp
    test_chf_default_products.cpp ${CMAKE_SOURCE_DIR}/nfs/chf/src/customer_products.cpp)
find_package(CURL REQUIRED)
target_link_libraries(sbi02_tests PRIVATE sbi_core sbi_generated CURL::libcurl GTest::gtest GTest::gtest_main)
gtest_discover_tests(sbi02_tests PROPERTIES TIMEOUT 60)

# ADR-0887: the N3IWF and the TNGF without sockets. A program of its own: it needs the NGAP codec.
find_package(OpenSSL 3 REQUIRED)
add_executable(non3gpp_gateway_tests test_non3gpp_gateway.cpp)
target_link_libraries(non3gpp_gateway_tests PRIVATE non3gpp_gateway ngap_core ngap_generated OpenSSL::Crypto GTest::gtest GTest::gtest_main)
gtest_discover_tests(non3gpp_gateway_tests PROPERTIES TIMEOUT 60)

# ADR-0907: the NSSAAF towards AAA servers.
add_executable(nssaaf_tests test_nssaaf.cpp)
target_link_libraries(nssaaf_tests PRIVATE nssaaf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(nssaaf_tests PROPERTIES TIMEOUT 60)

# ADR-0909: the UCMF's dictionary and provisionings.
add_executable(ucmf_tests test_ucmf.cpp)
target_link_libraries(ucmf_tests PRIVATE ucmf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(ucmf_tests PROPERTIES TIMEOUT 60)

# ADR-0935, ADR-0936: network slices, slice subnets of the 5G core and the management services under them.
add_executable(slice_management_tests test_slice_management.cpp test_network_slices.cpp)
target_link_libraries(slice_management_tests PRIVATE nssms_core nsms_core provisioning_store GTest::gtest GTest::gtest_main)
gtest_discover_tests(slice_management_tests PROPERTIES TIMEOUT 60)

# ADR-0910: the CBCF's text coding and warnings, and the NGAP messages of both.
add_executable(cbcf_tests test_cbcf.cpp)
target_link_libraries(cbcf_tests PRIVATE cbcf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(cbcf_tests PROPERTIES TIMEOUT 60)

# ADR-0911: the GBA BSF: bootstrapping, keys, push information, what a NAF gets.
add_executable(gba_bsf_tests test_gba_bsf.cpp)
target_link_libraries(gba_bsf_tests PRIVATE gba_bsf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(gba_bsf_tests PROPERTIES TIMEOUT 60)

# ADR-0912: the NSWOF: identities, SWa' messages, logins, Diameter peers.
add_executable(nswof_tests test_nswof.cpp)
target_link_libraries(nswof_tests PRIVATE nswof_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(nswof_tests PROPERTIES TIMEOUT 60)

# ADR-0913: the EASDF: DNS messages.
add_executable(easdf_tests test_easdf.cpp test_smf_edge_discovery.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/edge_discovery.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/epco.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/ue_ip_pool.cpp)
target_include_directories(easdf_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(easdf_tests PRIVATE easdf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(easdf_tests PROPERTIES TIMEOUT 60)

# ADR-0888: the SBI client and the other instances of its target. A program of its own, as each test
# sets the table that a process reads once.
add_executable(alternatives_tests test_alternatives.cpp test_chf_balance_request.cpp
    test_nf_profile.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/balance_request.cpp)
target_include_directories(alternatives_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(alternatives_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
target_compile_definitions(alternatives_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(alternatives_tests PROPERTIES TIMEOUT 60)

# ADR-1044: a program of its own, as a server reads the setting from the environment when it starts.
add_executable(told_parameters_tests test_told_parameters.cpp)
target_link_libraries(told_parameters_tests PRIVATE sbi_core ngap_core GTest::gtest GTest::gtest_main)
target_compile_definitions(told_parameters_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(told_parameters_tests PROPERTIES TIMEOUT 60)

# ADR-0993 to ADR-0995: the decisions of CAPIF. Its own small target, so it builds without
# conformance_tests.
add_executable(capif_access_tests test_capif_access.cpp)
target_link_libraries(capif_access_tests PRIVATE capif_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(capif_access_tests)
target_compile_definitions(conformance_tests PRIVATE SOURCE_ROOT="${CMAKE_SOURCE_DIR}")

# ADR-1112: the business tables of the functions, in a real PostgreSQL.
add_executable(function_tables_tests test_function_tables.cpp test_location.cpp
    ${CMAKE_SOURCE_DIR}/nfs/lmf/src/cells.cpp ${CMAKE_SOURCE_DIR}/nfs/gmlc/src/clients.cpp test_smsf_message_types.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smsf/src/message_types.cpp ${CMAKE_SOURCE_DIR}/nfs/smsf/src/mt_sms.cpp
    ${CMAKE_SOURCE_DIR}/nfs/eir/src/devices.cpp ${CMAKE_SOURCE_DIR}/nfs/eir/src/equipment_lists.cpp)
target_link_libraries(function_tables_tests PRIVATE
    node_config_store sbi_core nf_config sms_core GTest::gtest GTest::gtest_main)
target_compile_definitions(function_tables_tests PRIVATE SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(function_tables_tests PROPERTIES TIMEOUT 60)
