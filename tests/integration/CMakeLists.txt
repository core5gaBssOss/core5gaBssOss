find_package(CURL REQUIRED)
find_package(RdKafka CONFIG REQUIRED) # ADR-0355
find_package(redis++ CONFIG REQUIRED) # ADR-0369: the MTLF test clears NWDAF ML state in Valkey
find_package(libpqxx CONFIG REQUIRED)
find_package(GTest CONFIG REQUIRED)
# ADR-0283: the CDR retention test compiles CHF's own CdrWriter (see below), which talks to
# Doris over the MySQL protocol -- same package nfs/chf/CMakeLists.txt uses.
find_package(unofficial-libmariadb CONFIG REQUIRED)

add_executable(integration_tests
    test_hello_nf_registration.cpp
    test_metrics_fast_exit.cpp
    test_nrf_gap_closure.cpp
    test_amf_namf_communication.cpp
    test_amf_namf_location_eventexposure.cpp
    test_amf_namf_aiot_mbs_mt.cpp
    test_smf_pdu_session.cpp
    test_smf_event_exposure_nidd.cpp
    test_udm_uecm_sdm.cpp
    test_udm_ueau.cpp
    test_udm_ueau_gap_closure_214.cpp
    test_udm_uecm_gap_closure_215.cpp
    test_udm_uecm_gap_closure_216.cpp
    test_udm_uecm_gap_closure_217.cpp
    test_udm_uecm_gap_closure_218.cpp
    test_udm_uecm_gap_closure_219.cpp
    test_udm_uecm_gap_closure_220.cpp
    test_udm_uecm_gap_closure_221.cpp
    test_udm_uecm_gap_closure_227.cpp
    test_udm_sdm_gap_closure_228.cpp
    test_udm_sdm_gap_closure_230.cpp
    test_udm_sdm_gap_closure_232.cpp
    test_udm_store_bounds.cpp
    test_udm_sdm_gap_closure_233.cpp
    test_udm_sdm_gap_closure_234.cpp
    test_udm_sdm_gap_closure_235.cpp
    test_udm_sdm_gap_closure_236.cpp
    test_udm_sms_routing.cpp
    test_udm_pp_gap_closure_237.cpp
    test_udm_mt_niddau_rsds_ssau_ueid.cpp
    test_upf_event_exposure_gueip.cpp
    test_udr_context_data.cpp
    test_udr_store_bounds.cpp
    test_udr_unprovisioned_writes.cpp
    test_udr_404_causes.cpp
    test_udr_invalid_params.cpp
    test_udr_ondatachange_webhook.cpp
    test_sbi_core_concurrency.cpp
    test_http2_route_precedence.cpp
    test_tmf640_events.cpp
    test_http2_authorizer.cpp
    test_http2_client_ended_connection.cpp
    test_eir_authorization.cpp
    test_eir_shutdown.cpp
    test_gmlc_authorization.cpp
    test_gmlc_shutdown.cpp
    test_lmf_authorization.cpp
    test_lmf_shutdown.cpp
    test_nssf_authorization.cpp
    test_smf_shutdown.cpp
    test_nrf_shutdown.cpp
    test_amf_shutdown.cpp
    test_upf_shutdown.cpp
    test_adrf_shutdown.cpp
    test_tsctsf_shutdown.cpp
    test_dccf_shutdown.cpp
    test_smsf_shutdown.cpp
    test_nsacf_shutdown.cpp
    test_ausf_shutdown.cpp
    test_nssf_shutdown.cpp
    test_mfaf_shutdown.cpp
    test_nwdaf_shutdown.cpp
    test_chf_shutdown.cpp
    test_bsf_authorization.cpp
    test_bsf_shutdown.cpp
    test_bsf_existing_binding.cpp
    test_nsacf_smsf_tsctsf_authorization.cpp
    test_dccf_mfaf_authorization.cpp
    test_upf_ausf_authorization.cpp
    test_udr_authorization.cpp
    test_udm_authorization.cpp
    test_udm_shutdown.cpp
    test_pcf_authorization.cpp
    test_pcf_shutdown.cpp
    test_smf_amf_authorization.cpp
    test_nef_authorization.cpp
    test_nef_shutdown.cpp
    test_nef_uas_uuaa.cpp
    test_nrf_authorization.cpp
    test_nrf_invalid_params.cpp
    test_nrf_aiot_discovery_e2e.cpp
    test_chf_nwdaf_adrf_authorization.cpp
    test_scp_authorization.cpp
    test_scp_shutdown.cpp
    test_patch_conformance.cpp
    test_sbi_robustness.cpp
    test_udr_gap_closure_212.cpp
    test_udr_policy_data_gap_closure_213.cpp
    test_udr_exposure_data.cpp
    test_udr_aiot_data.cpp
    test_udr_oam_provisioning.cpp
    test_customer_orders.cpp
    test_company_limits.cpp
    test_purse.cpp
    test_included_amount.cpp
    test_udm_ueau_from_udr.cpp
    test_udm_udr_overload.cpp
    test_udm_invalid_params.cpp
    test_product_catalog_lossless.cpp
    test_balance_lossless.cpp
    test_balance_management_worker_pool.cpp
    test_party_lossless.cpp
    test_roaming_lossless.cpp
    # ADR-0382: the OAM provisioning validator + its store, compiled in (udr is an executable).
    ${CMAKE_SOURCE_DIR}/nfs/udr/src/oam_provisioning.cpp
    ${CMAKE_SOURCE_DIR}/nfs/udr/src/stores.cpp
    ${CMAKE_SOURCE_DIR}/nfs/udr/src/sim_keys.cpp
    test_smf_handover_n2sminfo.cpp
    test_smf_n2sminfo_dispatch.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/session_subscription.cpp test_smf_n2_setup_transfer.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/n2_sm_info.cpp
    test_smf_charging_update_queue.cpp
    test_smf_dl_data_paging.cpp
    test_smf_n4_identity.cpp
    test_smf_upf_pool.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/upf_pool.cpp
    test_amf_ngap_handover.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/handover.cpp test_smf_handover.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/smf_selection.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/slice_admission.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/nf_profile.cpp
    test_amf_pdu_session_resource_setup.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_setup.cpp
    test_amf_pdu_session_resource_modify.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_modify.cpp
    test_amf_pdu_session_resource_release.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_release.cpp
    test_amf_initial_context_setup.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/initial_context_setup.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/v2x.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/handover_messages.cpp
    test_amf_paging.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/paging.cpp
    test_access_policies.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/am_policy.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/access_policies.cpp
    test_slice_authentication.cpp test_external_login.cpp test_radio_capability.cpp test_public_warning.cpp
    test_ngap_codec_presence.cpp
    test_nsacf_slice_admission.cpp
    test_tps_spike_protection.cpp
    test_chaos_charging.cpp
    test_n28_sy_end_to_end.cpp
    test_udm_map_insert_subscriber_data.cpp
    test_chf_protocol_ceilings.cpp
    test_cap_scoped_charging.cpp
    test_cdr_event_bus.cpp
    test_nwdaf_phase_a.cpp
    test_mfaf.cpp
    test_dccf.cpp
    test_adrf.cpp
    test_nwdaf_phase_c.cpp
    test_nwdaf_ue_mobility_collection.cpp
    test_nwdaf_ue_communication_collection.cpp
    test_proportional_debit.cpp test_rating_evidence.cpp
    test_chf_usage_settlement.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/usage_settlement.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/reference_numbers.cpp
    test_charging_scope.cpp
    test_charging_condition.cpp
    test_catalog_candidates.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/catalog_candidates.cpp
    test_smf_pdu_session_charging_info.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/pdu_session_charging_info.cpp
    test_unit_pooling.cpp
    test_mcp_pii_governance.cpp
    test_protocol_attributes.cpp
    test_subscriber_lifecycle.cpp
    test_balance_shared_bucket.cpp
    test_cdr_billing_chain.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/billing_items.cpp
    test_udm_map_server.cpp
    test_nef_af_traffic_influence.cpp test_nef_ue_identity.cpp test_nef_location.cpp
    test_influence_over_scp.cpp
    test_cdr_retention.cpp
    # ADR-0283: the retention test drives CHF's REAL CdrWriter against a real Doris, so its
    # translation units are compiled in rather than the behaviour being re-implemented in a
    # fake. CHF is an executable, so there is no library target to link instead.
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_loader.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_journal.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_event_producer.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/proportional_debit.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/rating_evidence.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/charging_scope.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/charging_information.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/charging_condition.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/unit_pooling.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/protocol_attributes.cpp
    ${CMAKE_SOURCE_DIR}/tools/mcp-server/src/agent_scope.cpp
    ${CMAKE_SOURCE_DIR}/tools/mcp-server/src/pii_audit.cpp
    ${CMAKE_SOURCE_DIR}/tools/mcp-server/src/analytics.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_asn1.cpp
    ngap_test_gnb.cpp
    ue_nas_driver.cpp
    test_ausf_ue_authentication.cpp
    test_ausf_upu_protection.cpp
    test_pcf_policy_control.cpp
    test_pcf_ue_policy_event_exposure.cpp
    test_pcf_v2x_provisioning.cpp
    test_pcf_ue_policy_delivery.cpp
    test_pcf_am_mbs_policy_auth_control.cpp
    test_pcf_pdtq_bdt_policy_control.cpp
    test_nef_sms_ueid_dnaimapping_easdeployment.cpp
    test_nef_smcontext_authentication_ecsaddress.cpp
    test_nef_event_exposure.cpp
    test_nef_traffic_influence_inference_training.cpp
    test_nef_put_replaces_only.cpp
    test_nef_am_context_cause.cpp
    test_nef_sbi03_causes.cpp
    test_nef_encoded_af_id.cpp
    test_nef_store_bounds.cpp
    test_nef_expiry.cpp
    test_n28_spending_limit.cpp
    test_product_catalog_postgres.cpp
    test_subscriber_management_postgres.cpp
    test_roaming_interconnect_postgres.cpp
    test_chf_diameter_rar.cpp
    test_sctp_accept_timeout.cpp
    test_amf_peer_uri_encoding.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp
    test_smf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_nwdaf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_ausf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_pcf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_nssf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_chf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_adrf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_bsf_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_eir_invalid_params.cpp
    test_nef_invalid_params.cpp test_gmlc_invalid_params.cpp test_amf_invalid_params.cpp test_lmf_invalid_params.cpp test_mfaf_invalid_params.cpp test_tsctsf_invalid_params.cpp test_smsf_invalid_params.cpp
    test_pcf_peer_uri_encoding.cpp
)
# ADR-0605: the AMF's own URI builders (header-only nfs/amf/src/peer_uris.hpp), for this one file
# only, so no other test in the target can pick up an AMF-private header by accident.
set_source_files_properties(test_amf_peer_uri_encoding.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
# ADR-0642: the SMF's N2 transfer builder (nfs/smf/src/n2_sm_info.{hpp,cpp}), for this one test
# file only, so no other test in the target can pick up an SMF-private header by accident.
set_source_files_properties(test_smf_n2_setup_transfer.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/smf/src)
# ADR-0668: the SMF's per-ChargingDataRef charging queue (header-only charging_update_queue.hpp).
set_source_files_properties(test_smf_charging_update_queue.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/smf/src)
# ADR-1017: the test phones conceal their identity with the public keys of gen-lab-pki.sh.
set_source_files_properties(ue_nas_driver.cpp PROPERTIES
    COMPILE_DEFINITIONS HOME_NETWORK_KEYS="${CMAKE_SOURCE_DIR}/certs/udm")
# ADR-0643: the AMF's PDU Session Resource Setup codec (nfs/amf/src/pdu_session_resource_setup.*).
set_source_files_properties(test_smf_handover.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/smf/src)
set_source_files_properties(test_smf_invalid_params.cpp PROPERTIES
    COMPILE_DEFINITIONS "CONFIG_DIR=\"${CMAKE_SOURCE_DIR}/config\"")
set_source_files_properties(test_amf_ngap_handover.cpp PROPERTIES
    COMPILE_DEFINITIONS "CONFIG_DIR=\"${CMAKE_SOURCE_DIR}/config\"")
set_source_files_properties(test_nef_ue_identity.cpp test_nef_location.cpp test_slice_authentication.cpp test_external_login.cpp test_radio_capability.cpp test_public_warning.cpp PROPERTIES
    COMPILE_DEFINITIONS "CONFIG_DIR=\"${CMAKE_SOURCE_DIR}/config\"")
set_source_files_properties(test_amf_pdu_session_resource_setup.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
# ADR-0745 phase 2: the AMF's PDU Session Resource Modify codec (nfs/amf/src/pdu_session_resource_modify.*).
set_source_files_properties(test_amf_pdu_session_resource_modify.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
set_source_files_properties(test_amf_pdu_session_resource_release.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
# ADR-0665: the AMF's Initial Context Setup codec (nfs/amf/src/initial_context_setup.*).
set_source_files_properties(test_amf_initial_context_setup.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
# ADR-0656: the AMF's NGAP Paging codec and paging store (nfs/amf/src/paging.*).
set_source_files_properties(test_amf_paging.cpp PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/nfs/amf/src)
# ngap_core/ngap_generated (ADR-0260): test_smf_n2sminfo_dispatch.cpp builds REAL PER-encoded
# NGAP transfers to drive SMF's N2SmInfoType branches. Asserting on bytes SMF returns is not
# enough for those -- the branches only run on a transfer that actually decodes, so the test
# has to be able to encode one.
target_include_directories(integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src
                                                    ${CMAKE_SOURCE_DIR}/nfs/udr/src
                                                    ${CMAKE_SOURCE_DIR}/tools/mcp-server/src)
target_link_libraries(integration_tests PRIVATE non3gpp_gateway libpqxx::pqxx redis++::redis++_static unofficial::libmariadb RdKafka::rdkafka++ ss7_core tcap_core map_core tbcd_core diameter_core imsgwf_core cap_core sbi_core sbi_generated aka_crypto product_catalog_store subscriber_management_store roaming_interconnect_store balance_management_store provisioning_store ngap_core ngap_generated pfcp_core nf_config GTest::gtest GTest::gtest_main)
add_dependencies(integration_tests subscriber-management cbcf ucmf nssaaf nrf amf smf udm udr ausf pcf chf hello-nf upf nef nsacf product-catalog balance-management nwdaf mfaf dccf adrf eir gmlc lmf nssf bsf smsf tsctsf scp udsf)
target_compile_definitions(integration_tests PRIVATE
    NSSAAF_PATH="$<TARGET_FILE:nssaaf>"
    UCMF_PATH="$<TARGET_FILE:ucmf>"
    CBCF_PATH="$<TARGET_FILE:cbcf>"
    NRF_PATH="$<TARGET_FILE:nrf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    UDM_PATH="$<TARGET_FILE:udm>"
    UPF_PATH="$<TARGET_FILE:upf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    PCF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/pcf.json"
    UDM_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/udm.json"
    CHF_PATH="$<TARGET_FILE:chf>"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    CHF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/chf.json"
    # ADR-0353: the CAP scoping test needs the charging backends running, not just CHF --
    # a rating decision cannot be made without a catalog to rate against and a balance to
    # reserve from, which is exactly why the ceilings test could not assert one.
    SUBSCRIBER_MANAGEMENT_PATH="$<TARGET_FILE:subscriber-management>"
    PRODUCT_CATALOG_PATH="$<TARGET_FILE:product-catalog>"
    BALANCE_MANAGEMENT_PATH="$<TARGET_FILE:balance-management>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    MFAF_PATH="$<TARGET_FILE:mfaf>"
    DCCF_PATH="$<TARGET_FILE:dccf>"
    ADRF_PATH="$<TARGET_FILE:adrf>"
    HELLO_NF_PATH="$<TARGET_FILE:hello-nf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    NSACF_PATH="$<TARGET_FILE:nsacf>"
    EIR_PATH="$<TARGET_FILE:eir>"
    GMLC_PATH="$<TARGET_FILE:gmlc>"
    LMF_PATH="$<TARGET_FILE:lmf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    BSF_PATH="$<TARGET_FILE:bsf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    UDSF_PATH="$<TARGET_FILE:udsf>"
    TSCTSF_PATH="$<TARGET_FILE:tsctsf>"
    SCP_PATH="$<TARGET_FILE:scp>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)

include(GoogleTest)
gtest_discover_tests(integration_tests)

# ADR-0369: the MTLF end-to-end test trains a model twice through the Python sidecar inside one
# test, which does not fit CI's 120 s per-test default; it lives in its own binary so ctest's
# TIMEOUT property (which wins over --timeout) can be set for it alone.
add_executable(nwdaf_mtlf_integration_tests test_nwdaf_mtlf.cpp)
target_link_libraries(nwdaf_mtlf_integration_tests PRIVATE redis++::redis++_static sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_mtlf_integration_tests nrf adrf nwdaf)
target_compile_definitions(nwdaf_mtlf_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    ADRF_PATH="$<TARGET_FILE:adrf>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NWDAF_TRAINING_DIR="${CMAKE_SOURCE_DIR}/nfs/nwdaf/training"
)
gtest_discover_tests(nwdaf_mtlf_integration_tests PROPERTIES TIMEOUT 400)

# ADR-0885: charging records -> usage -> model -> analytics -> policy.
add_executable(nwdaf_usage_pipeline_tests test_nwdaf_usage_pipeline.cpp)
target_link_libraries(nwdaf_usage_pipeline_tests PRIVATE redis++::redis++_static
    unofficial::libmariadb sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_usage_pipeline_tests nrf adrf nwdaf pcf)
target_compile_definitions(nwdaf_usage_pipeline_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    ADRF_PATH="$<TARGET_FILE:adrf>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    NWDAF_TRAINING_DIR="${CMAKE_SOURCE_DIR}/nfs/nwdaf/training")
gtest_discover_tests(nwdaf_usage_pipeline_tests PROPERTIES TIMEOUT 400)

# ADR-0471: Nnwdaf_MLModelTraining subscription CRUD (an NWDAF in role mtlf behind a real NRF + Valkey).
add_executable(nwdaf_ml_training_sub_integration_tests test_nwdaf_ml_training_sub.cpp)
target_link_libraries(nwdaf_ml_training_sub_integration_tests PRIVATE redis++::redis++_static sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_ml_training_sub_integration_tests nrf nwdaf)
target_compile_definitions(nwdaf_ml_training_sub_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)
gtest_discover_tests(nwdaf_ml_training_sub_integration_tests PROPERTIES TIMEOUT 200)

# ADR-0471 increment 3: the FL client round logic. Compiles nfs/nwdaf's fl_client.cpp and
# training_executor.cpp directly (the NWDAF is an executable, not a library); no ports, no NFs.
find_package(Python3 COMPONENTS Interpreter QUIET)
add_executable(nwdaf_fl_client_tests test_nwdaf_fl_client.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/fl_client.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/fl_server.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/training_executor.cpp)
target_include_directories(nwdaf_fl_client_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src)
target_link_libraries(nwdaf_fl_client_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
target_compile_definitions(nwdaf_fl_client_tests PRIVATE
    NWDAF_TRAINING_DIR="${CMAKE_SOURCE_DIR}/nfs/nwdaf/training"
    FL_PYTHON="${Python3_EXECUTABLE}")
gtest_discover_tests(nwdaf_fl_client_tests PROPERTIES TIMEOUT 120)

# ADR-0758: the SMF's PFCP sequence number wraps within 3 octets. Compiles nfs/smf's pfcp_peer.cpp
# directly (the SMF is an executable, not a library). Binds the SMF's PFCP port 8806 and a loopback
# stand-in UPF on an ephemeral port; no NF processes.
add_executable(smf_pfcp_sequence_wrap_tests test_smf_pfcp_sequence_wrap.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/pfcp_peer.cpp)
target_include_directories(smf_pfcp_sequence_wrap_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(smf_pfcp_sequence_wrap_tests PRIVATE pfcp_core sbi_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(smf_pfcp_sequence_wrap_tests PROPERTIES TIMEOUT 60)

# ADR-0476: the duplicate-JSON-member detector (no ports, no NFs).
add_executable(sbi_json_duplicate_keys_tests test_sbi_json_duplicate_keys.cpp)
target_link_libraries(sbi_json_duplicate_keys_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(sbi_json_duplicate_keys_tests PROPERTIES TIMEOUT 60)

# ADR-0372: the LI_X2/LI_X3 delivery client over real OpenSSL mTLS. Its own binary -- it needs no
# NF processes (an in-process loopback TLS server stands in for the MDF), only li_core, OpenSSL,
# and the lab certs. Binds an ephemeral port, so it does not collide with CI's fixed test ports.
find_package(OpenSSL REQUIRED)
add_executable(li_x2x3_client_integration_tests test_li_x2x3_client.cpp)
target_link_libraries(li_x2x3_client_integration_tests PRIVATE
    li_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_x2x3_client_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_x2x3_client_integration_tests)

# ADR-0375: the MDF2 receiving side, driven by the real client over real mTLS. Same shape -- its
# own binary, li_core + OpenSSL + the lab certs, an ephemeral port, no NF processes.
add_executable(li_x2x3_server_integration_tests test_li_x2x3_server.cpp)
target_link_libraries(li_x2x3_server_integration_tests PRIVATE
    li_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_x2x3_server_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_x2x3_server_integration_tests)

# ADR-0376: the LI_HI2 Delivery Function against a loopback LEMF. Same shape as the two above.
add_executable(li_hi2_client_integration_tests test_li_hi2_client.cpp)
target_link_libraries(li_hi2_client_integration_tests PRIVATE
    li_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_hi2_client_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_hi2_client_integration_tests)

# ADR-0377: the MDF2 process end to end -- a real li-mdf provisioned over real X1, fed over real
# X2, delivering over real HI2 to a loopback LEMF. Needs Valkey; skips without it.
add_executable(li_mdf_integration_tests test_li_mdf.cpp)
target_link_libraries(li_mdf_integration_tests PRIVATE
    li_core sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_mdf_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    LI_MDF_PATH="$<TARGET_FILE:li-mdf>")
add_dependencies(li_mdf_integration_tests li-mdf)
gtest_discover_tests(li_mdf_integration_tests)

# ADR-0792: li-mdf and li-mdf3 exit promptly on SIGTERM (their keepalive wait ends on shutdown).
# Needs Valkey; skips without it.
add_executable(li_mdf_shutdown_tests test_li_mdf_shutdown.cpp)
target_link_libraries(li_mdf_shutdown_tests PRIVATE GTest::gtest GTest::gtest_main)
target_compile_definitions(li_mdf_shutdown_tests PRIVATE
    LI_MDF_PATH="$<TARGET_FILE:li-mdf>"
    LI_MDF3_PATH="$<TARGET_FILE:li-mdf3>")
add_dependencies(li_mdf_shutdown_tests li-mdf li-mdf3)
gtest_discover_tests(li_mdf_shutdown_tests PROPERTIES TIMEOUT 120)

# ADR-0462: the ADMF's LI_HI1 receiver at three levels -- Hi1Service (no deps), the PostgreSQL
# store and the real li-admf process over mTLS (both skip without the postgres-li database).
add_executable(li_admf_integration_tests test_li_admf.cpp test_li_admf_lipf.cpp test_li_admf_lifecycle.cpp)
target_link_libraries(li_admf_integration_tests PRIVATE
    li_admf_core li_core sbi_core nf_config libpqxx::pqxx OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
target_compile_definitions(li_admf_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    LI_ADMF_PATH="$<TARGET_FILE:li-admf>"
    LI_ADMF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/li-admf.json")
add_dependencies(li_admf_integration_tests li-admf)
gtest_discover_tests(li_admf_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0463: the shared POI runtime (libs/li-poi) on its own -- real LI_X1 over mTLS in, real LI_X2 out, no NF.
add_executable(li_poi_runtime_integration_tests test_li_poi_runtime.cpp)
target_link_libraries(li_poi_runtime_integration_tests PRIVATE
    li_poi li_core sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_poi_runtime_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_poi_runtime_integration_tests)

# ADR-0377: the AMF IRI-POI's own logic (X1 provisioning -> target store -> xIRI -> X2 emit),
# compiling nfs/amf/src/li_poi.cpp directly against a loopback MDF2 (li_core::X2X3Server) and a
# fake ADMF (sbi_core HTTP/2 client). No NF processes; the POI has no standalone binary. Uses a
# fixed LI_X1 port (the sbi server binds a fixed port) clear of the other tests'.
add_executable(li_amf_poi_integration_tests
    test_li_amf_poi.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/li_poi.cpp)
target_include_directories(li_amf_poi_integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(li_amf_poi_integration_tests PRIVATE
    li_core li_poi sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_amf_poi_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_amf_poi_integration_tests)

# Issue #10 (ADR-0488): the CHF IRI-POI's withheld-record tallies (chf_li_poi_records_withheld_total),
# compiling nfs/chf/src/li_poi.cpp directly as li_amf_poi_integration_tests does for the AMF's POI:
# real LI_X1 provisioning in, a loopback MDF2 out, no NF process. Fixed LI_X1 port 19866.
add_executable(li_chf_poi_integration_tests
    test_li_chf_poi.cpp ${CMAKE_SOURCE_DIR}/nfs/chf/src/li_poi.cpp)
target_include_directories(li_chf_poi_integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(li_chf_poi_integration_tests PRIVATE
    li_core li_poi diameter_core sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_chf_poi_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_chf_poi_integration_tests)

# The AMF IRI-POI end to end through the real `amf` process with li_poi enabled -- the harness
# ADR-0393/ADR-0440 named as their own increment. Its own binary: it needs li_core (the loopback
# MDF2 + xIRI decode) alongside the NGAP/NAS driver's ngap_generated -- the same coexistence the
# amf binary itself relies on (li_core is a hidden-visibility shared object, ADR-0364).
add_executable(li_amf_e2e_integration_tests
    test_li_amf_e2e.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(li_amf_e2e_integration_tests PRIVATE
    li_core li_poi sbi_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(li_amf_e2e_integration_tests nrf udr udm ausf pcf upf smf amf li-mdf li-admf)
target_compile_definitions(li_amf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    UPF_PATH="$<TARGET_FILE:upf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    LI_MDF_PATH="$<TARGET_FILE:li-mdf>"
    LI_ADMF_PATH="$<TARGET_FILE:li-admf>"
    AMF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/amf.json"
    SMF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smf.json"
    LI_MDF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/li-mdf.json"
    LI_ADMF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/li-admf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_amf_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0475: the UDM IRI-POI end to end through the real `udm` process with li_poi enabled, plus
# nrf (OAuth2 tokens, LI_X1 provisioning target) and udr (am-data for event 2). Its own binary,
# same reason li_amf_e2e_integration_tests is its own binary: li_core is a hidden-visibility
# shared object (ADR-0364) and the monolithic `integration_tests` target already links
# ngap_generated transitively (via its own AMF/NGAP test files) -- keeping li_core out of that
# shared binary avoids reintroducing the exact symbol clash ADR-0364 exists to prevent. No AMF/
# AUSF/PCF/SMF/UPF/gNB needed: every UDM xIRI this suite exercises is triggered by a direct SBI
# call to the real udm process, not by a NAS/NGAP-driven procedure.
add_executable(li_udm_e2e_integration_tests test_li_udm_e2e.cpp)
target_link_libraries(li_udm_e2e_integration_tests PRIVATE
    li_core li_poi sbi_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(li_udm_e2e_integration_tests nrf udr udm)
target_compile_definitions(li_udm_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    UDM_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/udm.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_udm_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0800: the UDR's shared PostgreSQL pool, through the real nrf + udr processes and the
# UDR's real database (pg_stat_activity). Its own binary, so it builds without integration_tests.
add_executable(udr_db_pool_integration_tests test_udr_db_pool.cpp)
target_link_libraries(udr_db_pool_integration_tests PRIVATE
    libpqxx::pqxx sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(udr_db_pool_integration_tests nrf udr)
target_compile_definitions(udr_db_pool_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(udr_db_pool_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0486: the SMSF's MO SMS handling + LI IRI-POI through the real smsf process and a real nrf;
# the AMF is an in-process HTTP/2 stand-in recording N1N2MessageTransfer (the AMF's own SMS relay
# is increment 3).
add_executable(li_smsf_e2e_integration_tests test_li_smsf_e2e.cpp)
target_link_libraries(li_smsf_e2e_integration_tests PRIVATE
    li_core li_poi sms_core sbi_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(li_smsf_e2e_integration_tests nrf smsf)
target_compile_definitions(li_smsf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_smsf_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0843: MO SMS from the real smsf to an SMS-IWMSC it discovers at a real nrf
# (Niwmsc_SMService_MoForwardSm); the SMS-IWMSC and the AMF are in-process HTTP/2 stand-ins.
add_executable(smsf_mo_iwmsc_integration_tests test_smsf_mo_iwmsc.cpp)
target_link_libraries(smsf_mo_iwmsc_integration_tests PRIVATE
    sms_core sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(smsf_mo_iwmsc_integration_tests nrf smsf)
target_compile_definitions(smsf_mo_iwmsc_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(smsf_mo_iwmsc_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0845: the real smsf's registration at the UDM and its SMS subscription check, against an
# in-process stand-in UDM (and a real nrf for the tokens).
add_executable(smsf_udm_registration_integration_tests test_smsf_udm_registration.cpp)
target_link_libraries(smsf_udm_registration_integration_tests PRIVATE
    sms_core sbi_core sbi_generated GTest::gtest GTest::gtest_main)
add_dependencies(smsf_udm_registration_integration_tests nrf smsf)
target_compile_definitions(smsf_udm_registration_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(smsf_udm_registration_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0848: SMS charging on N46 through the real nrf, smsf and chf, with a scripted balance.
add_executable(sms_charging_integration_tests test_sms_charging.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smsf/src/sms_charging.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/one_time_event.cpp)
target_include_directories(sms_charging_integration_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/nfs/smsf/src ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(sms_charging_integration_tests PRIVATE
    event_charging sms_core sbi_core sbi_generated redis++::redis++_static GTest::gtest
    GTest::gtest_main)
add_dependencies(sms_charging_integration_tests nrf smsf chf)
target_compile_definitions(sms_charging_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sms_charging_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0926: the MMSC and MMS charging on N100, through the real nrf, mmsc and chf; the MMSC's own
# PostgreSQL (MMSC_DATABASE_URL) or the suite skips.
add_executable(mmsc_tests test_mmsc.cpp)
target_link_libraries(mmsc_tests PRIVATE mmsc_core GTest::gtest_main)
add_dependencies(mmsc_tests nrf chf mmsc)
target_compile_definitions(mmsc_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    MMSC_PATH="$<TARGET_FILE:mmsc>"
    MMSC_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/mmsc.json"
)
gtest_discover_tests(mmsc_tests PROPERTIES TIMEOUT 300)

# ADR-0927: the EES and its charging on N49, through the real nrf, ees and chf; its registrations
# are in Valkey (EES_REDIS_URL) or the suite skips.
add_executable(ees_tests test_ees.cpp)
target_link_libraries(ees_tests PRIVATE ees_core GTest::gtest_main)
add_dependencies(ees_tests nrf chf ees)
target_compile_definitions(ees_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    EES_PATH="$<TARGET_FILE:ees>"
    EES_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/ees.json"
)
gtest_discover_tests(ees_tests PROPERTIES TIMEOUT 300)

# ADR-1032: the ECS with the real nrf and ees; its state is in Valkey (ECS_REDIS_URL) or the last
# tests skip.
add_executable(ecs_tests test_ecs.cpp)
target_link_libraries(ecs_tests PRIVATE ecs_core GTest::gtest_main)
add_dependencies(ecs_tests nrf ecs ees)
target_compile_definitions(ecs_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    ECS_PATH="$<TARGET_FILE:ecs>"
    EES_PATH="$<TARGET_FILE:ees>"
    ECS_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/ecs.json"
    EES_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/ees.json"
)
gtest_discover_tests(ecs_tests PROPERTIES TIMEOUT 300)

# ADR-1078: the ADAES with the real nrf, ecs and ees; its state is in Valkey (ADAES_REDIS_URL) or the
# last tests skip.
add_executable(adaes_tests test_adaes.cpp test_adaes_capif.cpp)
target_link_libraries(adaes_tests PRIVATE
    adaes_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(adaes_tests nrf adaes capif ecs ees)
target_compile_definitions(adaes_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CAPIF_PATH="$<TARGET_FILE:capif>"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    ADAES_PATH="$<TARGET_FILE:adaes>"
    ECS_PATH="$<TARGET_FILE:ecs>"
    EES_PATH="$<TARGET_FILE:ees>"
)
gtest_discover_tests(adaes_tests PROPERTIES TIMEOUT 300)

# ADR-1094: the MB-SMF with the real nrf and nef; the NEF's choice of an MB-SMF is compiled in.
add_executable(mbsmf_tests test_mbsmf.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/mbs_tmgi.cpp)
target_include_directories(mbsmf_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(mbsmf_tests PRIVATE
    mbsmf_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(mbsmf_tests nrf nef pcf mbsmf)
target_compile_definitions(mbsmf_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    MBSMF_PATH="$<TARGET_FILE:mbsmf>")
gtest_discover_tests(mbsmf_tests PROPERTIES TIMEOUT 120)

# ADR-1096: broadcasts from the MB-SMF over the AMF to scripted gNBs. Uses port 38412.
add_executable(broadcast_tests test_broadcast.cpp ngap_test_gnb.cpp)
target_link_libraries(broadcast_tests PRIVATE
    mbsmf_core sbi_generated ngap_core ngap_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(broadcast_tests nrf amf mbsmf upf mbstf mbsf nef)
target_compile_definitions(broadcast_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    UPF_PATH="$<TARGET_FILE:upf>"
    MBSMF_PATH="$<TARGET_FILE:mbsmf>"
    MBSTF_PATH="$<TARGET_FILE:mbstf>"
    MBSF_PATH="$<TARGET_FILE:mbsf>"
    NEF_PATH="$<TARGET_FILE:nef>")
gtest_discover_tests(broadcast_tests PROPERTIES TIMEOUT 120)

# ADR-1107: messages between applications and devices; the real msgin5g and msggw with seal.
add_executable(msgin5g_tests test_msgin5g.cpp)
target_link_libraries(msgin5g_tests PRIVATE msgin5g_core msggw_core sbi_generated redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(msgin5g_tests nrf seal msgin5g msggw)
target_compile_definitions(msgin5g_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    SEAL_PATH="$<TARGET_FILE:seal>"
    MSGIN5G_PATH="$<TARGET_FILE:msgin5g>"
    MSGGW_PATH="$<TARGET_FILE:msggw>")
gtest_discover_tests(msgin5g_tests PROPERTIES TIMEOUT 120)

# ADR-1108: calls of applications, with a scripted NEF.
add_executable(mmtel_tests test_mmtel.cpp)
target_link_libraries(mmtel_tests PRIVATE mmtel_core sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(mmtel_tests PROPERTIES TIMEOUT 60)

# ADR-1099: the MBSF with a clock and other functions of the test.
add_executable(mbsf_tests test_mbsf.cpp test_nef_mbs_broadcasts.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/mbs_broadcasts.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/group_messages.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/discovery.cpp)
target_include_directories(mbsf_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(mbsf_tests PRIVATE mbsf_core aka_crypto sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(mbsf_tests PROPERTIES TIMEOUT 120)

# ADR-1098: the MBSTF, its packets read by a receiver of the test, and with the real nrf.
add_executable(mbstf_tests test_mbstf_distribution.cpp test_mbstf.cpp)
target_link_libraries(mbstf_tests PRIVATE
    mbstf_core sbi_generated redis++::redis++_static OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(mbstf_tests nrf mbstf)
target_compile_definitions(mbstf_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    MBSTF_PATH="$<TARGET_FILE:mbstf>")
gtest_discover_tests(mbstf_tests PROPERTIES TIMEOUT 120)

# ADR-1088: the SEAL server with the real nrf.
add_executable(seal_tests test_seal.cpp test_seal_identity.cpp test_seal_places.cpp test_seal_quality.cpp)
target_link_libraries(seal_tests PRIVATE seal_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(seal_tests nrf udr udm nef seal)
target_compile_definitions(seal_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    NEF_PATH="$<TARGET_FILE:nef>"
    SEAL_PATH="$<TARGET_FILE:seal>")
gtest_discover_tests(seal_tests PROPERTIES TIMEOUT 120)

# ADR-0972: the UAE server for drones through the real nrf, nef and uae; its subscriptions are in
# Valkey (UAE_REDIS_URL) or the last tests skip.
add_executable(uae_tests test_uae.cpp)
target_link_libraries(uae_tests PRIVATE uae_core GTest::gtest_main)
add_dependencies(uae_tests nrf nef aanf uae)
target_compile_definitions(uae_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    UAE_PATH="$<TARGET_FILE:uae>"
    AANF_PATH="$<TARGET_FILE:aanf>"
    AANF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/aanf.json"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    UAE_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/uae.json"
)
gtest_discover_tests(uae_tests PROPERTIES TIMEOUT 300)

# ADR-0978: the VAE server for vehicles, in the same way (VAE_REDIS_URL).
add_executable(vae_tests test_vae.cpp)
target_link_libraries(vae_tests PRIVATE vae_core GTest::gtest_main)
add_dependencies(vae_tests nrf nef aanf vae)
target_compile_definitions(vae_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    VAE_PATH="$<TARGET_FILE:vae>"
    AANF_PATH="$<TARGET_FILE:aanf>"
    AANF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/aanf.json"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    VAE_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/vae.json"
)
gtest_discover_tests(vae_tests PROPERTIES TIMEOUT 300)

# ADR-0979: the ADM for Ambient IoT devices through the real nrf, udr and adm.
add_executable(adm_tests test_adm.cpp)
target_link_libraries(adm_tests PRIVATE adm_core sbi_core GTest::gtest_main)
add_dependencies(adm_tests nrf udr adm)
target_compile_definitions(adm_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    ADM_PATH="$<TARGET_FILE:adm>"
    ADM_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/adm.json"
)
gtest_discover_tests(adm_tests PROPERTIES TIMEOUT 300)

# ADR-0980, ADR-0981: Ambient IoT through the real nrf, udr, adm, amf and aiotf.
add_executable(aiotf_tests test_aiotf.cpp ngap_test_gnb.cpp)
target_link_libraries(aiotf_tests PRIVATE
    aiot_core ngap_core ngap_generated sbi_core sbi_generated GTest::gtest_main)
add_dependencies(aiotf_tests nrf udr adm amf aiotf nef)
target_compile_definitions(aiotf_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    ADM_PATH="$<TARGET_FILE:adm>"
    AMF_PATH="$<TARGET_FILE:amf>"
    AIOTF_PATH="$<TARGET_FILE:aiotf>"
    NEF_PATH="$<TARGET_FILE:nef>"
)
gtest_discover_tests(aiotf_tests PROPERTIES TIMEOUT 300)

# ADR-0928: the 5G DDNMF, PC3a and its charging on N48, through the real nrf, udr, udm, aanf, chf
# and ddnmf; its entries are in Valkey (DDNMF_REDIS_URL) or the last tests skip.
add_executable(ddnmf_tests test_ddnmf.cpp)
target_link_libraries(ddnmf_tests PRIVATE ddnmf_core GTest::gtest_main)
add_dependencies(ddnmf_tests nrf udr udm aanf chf ddnmf)
target_compile_definitions(ddnmf_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AANF_PATH="$<TARGET_FILE:aanf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    DDNMF_PATH="$<TARGET_FILE:ddnmf>"
    DDNMF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/ddnmf.json"
)
gtest_discover_tests(ddnmf_tests PROPERTIES TIMEOUT 300)

# ADR-0897: charging of API calls on N44 through the real nrf, nef and chf, with a scripted balance.
add_executable(nef_charging_integration_tests test_nef_charging.cpp)
target_link_libraries(nef_charging_integration_tests PRIVATE
    sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(nef_charging_integration_tests nrf nef chf capif)
target_compile_definitions(nef_charging_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CAPIF_PATH="$<TARGET_FILE:capif>"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nef_charging_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0900: the NSSF asks the NWDAF for the load of its slices, N34.
add_executable(nssf_slice_load_integration_tests test_nssf_slice_load.cpp test_nssf_target_amf.cpp)
target_link_libraries(nssf_slice_load_integration_tests PRIVATE
    sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(nssf_slice_load_integration_tests nrf nssf)
target_compile_definitions(nssf_slice_load_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nssf_slice_load_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0898: network slice status for an AF, N82, through the real nrf, nef and nsacf.
add_executable(nef_slice_status_integration_tests test_nef_slice_status.cpp)
target_link_libraries(nef_slice_status_integration_tests PRIVATE
    sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(nef_slice_status_integration_tests nrf nef nsacf)
target_compile_definitions(nef_slice_status_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    NSACF_PATH="$<TARGET_FILE:nsacf>"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nef_slice_status_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0914: several NSACFs and one maximum, N99 and N97, through the real nrf and nsacf.
add_executable(nsacf_hierarchy_integration_tests test_nsacf_hierarchy.cpp)
target_link_libraries(nsacf_hierarchy_integration_tests PRIVATE
    sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(nsacf_hierarchy_integration_tests nrf nsacf)
target_compile_definitions(nsacf_hierarchy_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSACF_PATH="$<TARGET_FILE:nsacf>"
    NSACF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nsacf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nsacf_hierarchy_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0880: repeated charging requests, with a real Valkey.
add_executable(chf_repeated_requests_tests test_chf_repeated_requests.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/repeated_requests.cpp)
target_include_directories(chf_repeated_requests_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(chf_repeated_requests_tests PRIVATE
    nf_config sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
gtest_discover_tests(chf_repeated_requests_tests PROPERTIES TIMEOUT 60)

# ADR-0888: a second CHF takes over in the middle of a request.
add_executable(chf_failover_tests test_chf_failover.cpp)
target_link_libraries(chf_failover_tests PRIVATE sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(chf_failover_tests nrf chf)
target_compile_definitions(chf_failover_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CHF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/chf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(chf_failover_tests PROPERTIES TIMEOUT 120)

# ADR-0849: the bill made from a data session's Release CDR, through the real nrf and chf.
add_executable(release_cdr_amount_tests test_release_cdr_amount.cpp)
target_link_libraries(release_cdr_amount_tests PRIVATE sbi_core cap_core tcap_core ss7_core tbcd_core
    GTest::gtest GTest::gtest_main)
add_dependencies(release_cdr_amount_tests nrf chf)
target_compile_definitions(release_cdr_amount_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(release_cdr_amount_tests PROPERTIES TIMEOUT 120)

# ADR-0850: every customer is rated from the products they bought, through the real nrf and chf.
add_executable(customer_products_tests test_customer_products.cpp)
target_link_libraries(customer_products_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(customer_products_tests nrf chf)
target_compile_definitions(customer_products_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CHF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/chf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(customer_products_tests PROPERTIES TIMEOUT 120)

# ADR-0844: SMS phone to phone through the real nrf, udr, udm, smsf and smsc, with an AMF stand-in;
# the SMSC's own PostgreSQL (SMSC_DATABASE_URL, CI's postgres-smsc) or the suite skips.
add_executable(smsc_e2e_integration_tests test_smsc_e2e.cpp)
target_link_libraries(smsc_e2e_integration_tests PRIVATE
    sms_core sbi_core sbi_generated provisioning_store libpqxx::pqxx GTest::gtest GTest::gtest_main)
add_dependencies(smsc_e2e_integration_tests nrf udr udm smsf smsc smsrouter)
target_compile_definitions(smsc_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    SMSC_PATH="$<TARGET_FILE:smsc>"
    SMSROUTER_PATH="$<TARGET_FILE:smsrouter>"
    UDM_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/udm.json"
    SMSROUTER_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsrouter.json"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    SMSC_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsc.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(smsc_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0488: the CHF IRI-POI (TS 33.128 7.19 ChargingDataEvent) at the real chf process, with real
# LI_X1 provisioning (ChargingDataEvents extension) and a loopback MDF2.
add_executable(li_chf_e2e_integration_tests test_li_chf_e2e.cpp)
target_link_libraries(li_chf_e2e_integration_tests PRIVATE
    li_core li_poi diameter_core sbi_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(li_chf_e2e_integration_tests nrf chf)
target_compile_definitions(li_chf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CHF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/chf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_chf_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0487 increment 1: the NEF IRI-POI (TS 33.128 7.7.6.1.2 NEFAFSessionWithQoSProvision) at the
# real nef process, with real LI_X1 provisioning and a loopback MDF2.
add_executable(li_nef_e2e_integration_tests test_li_nef_e2e.cpp)
target_link_libraries(li_nef_e2e_integration_tests PRIVATE
    li_core li_poi sbi_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(li_nef_e2e_integration_tests nrf nef)
target_compile_definitions(li_nef_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    NEF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nef.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_nef_e2e_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0489: the NWDAF IRI-POI (TS 33.128 7.16 subscription / notification / analytics query) at
# the real nwdaf process, with real LI_X1 provisioning and a loopback MDF2. Needs Valkey.
add_executable(li_nwdaf_e2e_integration_tests test_li_nwdaf_e2e.cpp)
target_link_libraries(li_nwdaf_e2e_integration_tests PRIVATE
    li_core li_poi sbi_core sbi_generated OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(li_nwdaf_e2e_integration_tests nrf nwdaf)
target_compile_definitions(li_nwdaf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    NWDAF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/nwdaf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(li_nwdaf_e2e_integration_tests PROPERTIES TIMEOUT 300)

# How a phone leaves the network and comes back, through the real AMF over NGAP/NAS (ADR-0393,
# ADR-0896, ADR-0960).
add_executable(amf_deregistration_tests
    test_amf_deregistration.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(amf_deregistration_tests PRIVATE
    provisioning_store
    sbi_core ngap_core ngap_generated aka_crypto redis++::redis++_static OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(amf_deregistration_tests nrf udr udm ausf pcf smf amf nef bsf tsctsf)
target_compile_definitions(amf_deregistration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    BSF_PATH="$<TARGET_FILE:bsf>"
    TSCTSF_PATH="$<TARGET_FILE:tsctsf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(amf_deregistration_tests PROPERTIES TIMEOUT 300)

# ADR-0894: the AMF asks the 5G-EIR about the phone during the initial registration (N17).
add_executable(amf_equipment_check_tests
    test_amf_equipment_check.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(amf_equipment_check_tests PRIVATE
    sbi_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(amf_equipment_check_tests nrf udr udm ausf pcf eir amf)
target_compile_definitions(amf_equipment_check_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    EIR_PATH="$<TARGET_FILE:eir>"
    AMF_PATH="$<TARGET_FILE:amf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(amf_equipment_check_tests PROPERTIES TIMEOUT 300)

# ADR-1114: where a phone is, from the client's question to the operator's table of cells.
add_executable(location_e2e_tests test_location_e2e.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(location_e2e_tests PRIVATE
    node_config_store sbi_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(location_e2e_tests nrf udr udm ausf pcf amf lmf gmlc)
target_compile_definitions(location_e2e_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    LMF_PATH="$<TARGET_FILE:lmf>"
    GMLC_PATH="$<TARGET_FILE:gmlc>"
    SOURCE_ROOT="${CMAKE_SOURCE_DIR}"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(location_e2e_tests PROPERTIES TIMEOUT 300)

# ADR-0486 increment 3a: Registration with SMS over NAS (TS 23.502 4.13.3.1) through the real AMF
# over NGAP/NAS, with a real SMSF answering Nsmsf_SMService_Activate.
add_executable(amf_sms_integration_tests
    test_amf_sms_registration.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(amf_sms_integration_tests PRIVATE
    sms_core sbi_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(amf_sms_integration_tests nrf udr udm ausf pcf smsf amf)
target_compile_definitions(amf_sms_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(amf_sms_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0400: the UDSF suite -- its own binary (depends only on nrf + udsf, like the MTLF suite), so
# it builds without the whole NF estate. Also carries the UDSF logic unit tests (no processes).
add_executable(udsf_integration_tests test_udsf.cpp test_udsf_shutdown.cpp)
target_link_libraries(udsf_integration_tests PRIVATE udsf_core sbi_core sbi_generated redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(udsf_integration_tests nrf udsf)
target_compile_definitions(udsf_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDSF_PATH="$<TARGET_FILE:udsf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)
gtest_discover_tests(udsf_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0466: the advertised IPv4 (literal or "auto"), in sbi-core for every NF since ADR-0518. Opens
# no listening port (UDP connect() only).
add_executable(upf_advertised_address_tests test_upf_advertised_address.cpp)
target_link_libraries(upf_advertised_address_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(upf_advertised_address_tests)

# ADR-0863: the real upf with its datapath; skipped without the capabilities (see the file).
add_executable(upf_idle_datapath_tests test_upf_idle_datapath.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/handover.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/dl_data_paging.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/downlink_rule.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/relay_rules.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/uplink_classifier.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/pcc_flows.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/n4u.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/neighbor_discovery.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/vn_groups.cpp)
target_include_directories(upf_idle_datapath_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src
    ${CMAKE_SOURCE_DIR}/libs/nf-config/include)
target_link_libraries(upf_idle_datapath_tests PRIVATE sbi_generated ngap_core ngap_generated pfcp_core sbi_core cap GTest::gtest GTest::gtest_main)
add_dependencies(upf_idle_datapath_tests upf)
target_compile_definitions(upf_idle_datapath_tests PRIVATE UPF_PATH="$<TARGET_FILE:upf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    UPF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/upf.json")
gtest_discover_tests(upf_idle_datapath_tests PROPERTIES TIMEOUT 120 RESOURCE_LOCK pfcp_8805)

# ADR-0759: the UPF's PFCP Sequence Number allocator (header-only) wraps within 3 octets.
add_executable(upf_pfcp_sequence_tests test_upf_pfcp_sequence.cpp)
target_include_directories(upf_pfcp_sequence_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/upf/src)
target_link_libraries(upf_pfcp_sequence_tests PRIVATE pfcp_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(upf_pfcp_sequence_tests)

# ADR-0464: the CC chain -- UPF CC-POI (real upf::UpfLiPoi, packets fed through its tap seam) ->
# X3 -> the real li-mdf3 process -> HI3 -> a loopback LEMF. Needs Valkey; skips without it.
add_executable(li_cc_chain_integration_tests test_li_cc_chain.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/li_poi.cpp)
target_include_directories(li_cc_chain_integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/upf/src)
target_link_libraries(li_cc_chain_integration_tests PRIVATE
    li_poi li_core sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
target_compile_definitions(li_cc_chain_integration_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    LI_MDF3_PATH="$<TARGET_FILE:li-mdf3>")
add_dependencies(li_cc_chain_integration_tests li-mdf3)
gtest_discover_tests(li_cc_chain_integration_tests)

# ADR-0477: NRF discovery authorization filter (allowedNfTypes/Plmns/Nssais); ADR-0574: NFUpdate /
# UpdateSubscription checks and the registry's atomic update. Pure logic, no ports.
add_executable(nrf_discovery_authz_tests test_nrf_discovery_authz.cpp test_nrf_token_authz.cpp
    test_nrf_nf_update.cpp test_nrf_aiot_discovery.cpp test_nrf_profile_filter.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/profile_filter.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/nf_profile.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/aiot_discovery.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/discovery_authz.cpp ${CMAKE_SOURCE_DIR}/nfs/nrf/src/token_authz.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/nf_update.cpp ${CMAKE_SOURCE_DIR}/nfs/nrf/src/registry.cpp
    test_nrf_other_networks_rules.cpp ${CMAKE_SOURCE_DIR}/nfs/nrf/src/other_networks.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/form.cpp)
target_include_directories(nrf_discovery_authz_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nrf/src)
target_link_libraries(nrf_discovery_authz_tests PRIVATE sbi_core nf_config GTest::gtest GTest::gtest_main)
gtest_discover_tests(nrf_discovery_authz_tests PROPERTIES TIMEOUT 60)

# ADR-0506: the NF's NRF heart-beat re-registers after an NRF restart. In-process NRF stand-in on
# an ephemeral port; no NF processes.
add_executable(sbi_nrf_heartbeat_tests test_nrf_heartbeat.cpp)
target_link_libraries(sbi_nrf_heartbeat_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
target_compile_definitions(sbi_nrf_heartbeat_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sbi_nrf_heartbeat_tests PROPERTIES TIMEOUT 60)

# ADR-0518: an NF registers its advertised_ipv4 (literal or "auto"), not 127.0.0.1. The real EIR
# binary against an in-process NRF stand-in on an ephemeral port; ports 28761-28762.
add_executable(nf_profile_address_tests test_nf_profile_address.cpp)
target_link_libraries(nf_profile_address_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(nf_profile_address_tests eir)
target_compile_definitions(nf_profile_address_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    EIR_PATH="$<TARGET_FILE:eir>"
    EIR_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/eir.json")
gtest_discover_tests(nf_profile_address_tests PROPERTIES TIMEOUT 90)

# ADR-0478: the opt-in TLS 1.2 floor. In-process server on an ephemeral port; no NF processes.
add_executable(sbi_tls_min_version_tests test_sbi_tls_min_version.cpp)
target_link_libraries(sbi_tls_min_version_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
target_compile_definitions(sbi_tls_min_version_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sbi_tls_min_version_tests PROPERTIES TIMEOUT 60)

# ADR-0875: certificates, CAs, revocation lists and token keys that change while server and client
# run. Own certificates made with openssl, an ephemeral port; no NF processes.
add_executable(sbi_credentials_tests test_sbi_credentials.cpp)
target_link_libraries(sbi_credentials_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(sbi_credentials_tests PROPERTIES TIMEOUT 60)

# ADR-0794: TlsConfig::require_client_cert (default mTLS unchanged; opt-out for the CCF onboarding
# listener). In-process server on an ephemeral port; no NF processes.
add_executable(sbi_tls_client_cert_optional_tests test_sbi_tls_client_cert_optional.cpp)
target_link_libraries(sbi_tls_client_cert_optional_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
target_compile_definitions(sbi_tls_client_cert_optional_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sbi_tls_client_cert_optional_tests PROPERTIES TIMEOUT 60)

# ADR-0667: the SBI HTTP/2 server under concurrent streams on one TLS connection. In-process server
# on an ephemeral port; no NF processes.
add_executable(sbi_server_concurrent_streams_tests test_sbi_server_concurrent_streams.cpp)
target_link_libraries(sbi_server_concurrent_streams_tests PRIVATE sbi_core nf_config GTest::gtest GTest::gtest_main)
target_compile_definitions(sbi_server_concurrent_streams_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sbi_server_concurrent_streams_tests PROPERTIES TIMEOUT 60)

# ADR-0491: two real SEPPs (PLMN 001/01 and 001/02) negotiate N32-c with TLS security and relay a
# consumer's request to PLMN B's real NRF over N32-f. Fixed ports 7820-7823, 7777.
add_executable(sepp_e2e_integration_tests test_sepp_e2e.cpp)
target_link_libraries(sepp_e2e_integration_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(sepp_e2e_integration_tests nrf sepp)
target_compile_definitions(sepp_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SEPP_PATH="$<TARGET_FILE:sepp>"
    SEPP_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/sepp.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sepp_e2e_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0915: N27, two NRFs behind those two SEPPs. Fixed ports 7777, 7877, 7820-7823.
find_package(jwt-cpp CONFIG REQUIRED)
add_executable(nrf_other_networks_integration_tests test_nrf_other_networks.cpp)
target_link_libraries(nrf_other_networks_integration_tests PRIVATE pfcp_core sbi_core jwt-cpp::jwt-cpp GTest::gtest GTest::gtest_main)
add_dependencies(nrf_other_networks_integration_tests nrf nssf pcf sepp smf chf)
target_compile_definitions(nrf_other_networks_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    SEPP_PATH="$<TARGET_FILE:sepp>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nrf_other_networks_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0919: N47, the rules of the visited SMF and of the home CHF.
add_executable(visited_charging_tests test_visited_charging.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/roaming_charging.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/charging_sessions.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/pdu_session_charging_info.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/visited_networks.cpp)
target_include_directories(visited_charging_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/nfs/smf/src ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(visited_charging_tests PRIVATE sbi_generated sbi_core nf_config
    redis++::redis++_static GTest::gtest GTest::gtest_main)
gtest_discover_tests(visited_charging_tests PROPERTIES TIMEOUT 60)

# ADR-0495: AKMA end to end -- real UDR, UDM, AUSF (5G-AKA) and AAnF; the test is the UE and the
# AF. Needs the UDR's PostgreSQL and Valkey (AUSF KAUSF store, AAnF contexts).
add_executable(akma_e2e_integration_tests test_akma_e2e.cpp test_aanf_authorization.cpp
    test_aanf_invalid_params.cpp test_aanf_shutdown.cpp test_gba.cpp)
target_link_libraries(akma_e2e_integration_tests PRIVATE
    akma_af_core libpqxx::pqxx redis++::redis++_static sbi_core sbi_generated aka_crypto GTest::gtest GTest::gtest_main)
add_dependencies(akma_e2e_integration_tests nrf udr udm ausf aanf nef akma-af balance-management hss gba-bsf)
target_compile_definitions(akma_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    AANF_PATH="$<TARGET_FILE:aanf>"
    AKMA_AF_PATH="$<TARGET_FILE:akma-af>"
    HSS_PATH="$<TARGET_FILE:hss>"
    GBA_BSF_PATH="$<TARGET_FILE:gba-bsf>"
    BALANCE_MANAGEMENT_PATH="$<TARGET_FILE:balance-management>"
    NEF_PATH="$<TARGET_FILE:nef>"
    AANF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/aanf.json"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(akma_e2e_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0912: a phone joins a WLAN with its SIM -- real NRF, UDR, UDM, AUSF, NSWOF.
add_executable(nswo_e2e_integration_tests test_nswo.cpp)
target_link_libraries(nswo_e2e_integration_tests PRIVATE nswof_core GTest::gtest GTest::gtest_main)
add_dependencies(nswo_e2e_integration_tests nrf udr udm ausf nswof)
target_compile_definitions(nswo_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    NSWOF_PATH="$<TARGET_FILE:nswof>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nswo_e2e_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0745, ADR-0953: the PCF's rules and rates at the SMF -- real NRF, SMF, PCF; scripted UPF, CHF.
add_executable(smf_policy_integration_tests test_smf_voice_sdf_flow.cpp test_smf_slice_places.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/slice_places.cpp)
target_include_directories(smf_policy_integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(smf_policy_integration_tests PRIVATE
    sbi_core pfcp_core nf_config GTest::gtest GTest::gtest_main)
add_dependencies(smf_policy_integration_tests nrf pcf smf)
target_compile_definitions(smf_policy_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(smf_policy_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0839, ADR-0955: calls over Ro, Nchf and CAP -- real NRF, CHF, product-catalog, balance.
add_executable(chf_calls_integration_tests test_chf_ro_charging.cpp)
target_link_libraries(chf_calls_integration_tests PRIVATE
    imsgwf_core product_catalog_store diameter_core ss7_core tcap_core cap_core tbcd_core sbi_core
    sbi_generated redis++::redis++_static libpqxx::pqxx GTest::gtest GTest::gtest_main)
add_dependencies(chf_calls_integration_tests nrf chf product-catalog balance-management
    subscriber-management)
target_compile_definitions(chf_calls_integration_tests PRIVATE
    CHF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/chf.json"
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    PRODUCT_CATALOG_PATH="$<TARGET_FILE:product-catalog>"
    BALANCE_MANAGEMENT_PATH="$<TARGET_FILE:balance-management>"
    SUBSCRIBER_MANAGEMENT_PATH="$<TARGET_FILE:subscriber-management>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(chf_calls_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0954: background work goes on after a store restarted -- real NRF, ADRF.
add_executable(store_restart_tests test_store_restart.cpp test_valkey_failover.cpp)
target_link_libraries(store_restart_tests PRIVATE sbi_core nf_config redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(store_restart_tests nrf adrf)
target_compile_definitions(store_restart_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    ADRF_PATH="$<TARGET_FILE:adrf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(store_restart_tests PROPERTIES TIMEOUT 120)

# ADR-0913: DNS for phones at the edge -- real NRF, EASDF.
add_executable(easdf_e2e_integration_tests test_easdf_e2e.cpp)
target_link_libraries(easdf_e2e_integration_tests PRIVATE easdf_core GTest::gtest GTest::gtest_main)
add_dependencies(easdf_e2e_integration_tests nrf easdf)
target_compile_definitions(easdf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    EASDF_PATH="$<TARGET_FILE:easdf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(easdf_e2e_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0498: AF requested QoS through the TSCTSF -- real NRF, UDR, UDM, BSF, PCF, TSCTSF, NEF.
add_executable(tsctsf_e2e_integration_tests test_tsctsf_e2e.cpp)
target_link_libraries(tsctsf_e2e_integration_tests PRIVATE sbi_core provisioning_store GTest::gtest GTest::gtest_main)
add_dependencies(tsctsf_e2e_integration_tests nrf udr udm bsf pcf tsctsf nef)
target_compile_definitions(tsctsf_e2e_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    BSF_PATH="$<TARGET_FILE:bsf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    TSCTSF_PATH="$<TARGET_FILE:tsctsf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(tsctsf_e2e_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0490: TS 29.500 User-Agent from nf_config::load through the SBI client. Ephemeral port.
add_executable(sbi_user_agent_tests test_sbi_user_agent.cpp)
target_link_libraries(sbi_user_agent_tests PRIVATE sbi_core nf_config GTest::gtest GTest::gtest_main)
target_compile_definitions(sbi_user_agent_tests PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(sbi_user_agent_tests PROPERTIES TIMEOUT 60)

# ADR-0484: LI stage 4 -- the pure logic datapath.cpp pulls out of its ring-buffer handling
# (TUN write + CC-POI dispatch, datapath_internal.hpp). Compiles the real datapath.cpp (same file
# the upf binary links) so no behaviour is duplicated; needs libbpf/libcap to compile (datapath.cpp
# includes their headers unconditionally) but never calls Datapath::create(), so no BPF object,
# CAP_NET_ADMIN, or CAP_BPF is needed to run it. Pure logic, no ports.
# nfs/upf/CMakeLists.txt already does this same pkg_check_modules call, but its IMPORTED_TARGET is
# scoped to that directory's own subtree -- not visible here, hence the repeat.
find_package(PkgConfig REQUIRED)
pkg_check_modules(libbpf REQUIRED IMPORTED_TARGET libbpf)
pkg_check_modules(libcap REQUIRED IMPORTED_TARGET libcap)
find_package(spdlog CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED) # ADR-0661: usage_exposure.cpp
# ADR-0645: the userspace downlink's pure logic (downlink.cpp) is tested here too, same reasons.
add_executable(upf_datapath_internal_tests test_upf_datapath_internal.cpp test_upf_downlink.cpp
    test_upf_usage_meter.cpp test_upf_uplink.cpp test_upf_measurements.cpp test_upf_sdf_classifier.cpp
    test_upf_usage_exposure.cpp test_upf_rate_limiter.cpp test_upf_n6_config.cpp test_upf_mbs.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/mbs.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/datapath.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/n6_config.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/downlink.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/uplink.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/n9.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/vn.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/usage_meter.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/sdf_classifier.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/usage_exposure.cpp)
target_include_directories(upf_datapath_internal_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/upf/src)
target_link_libraries(upf_datapath_internal_tests PRIVATE
    PkgConfig::libbpf PkgConfig::libcap spdlog::spdlog nlohmann_json::nlohmann_json pfcp_core
    GTest::gtest GTest::gtest_main)
target_compile_definitions(upf_datapath_internal_tests PRIVATE
    GTPU_BPF_OBJ_PATH="unused-by-this-test")
gtest_discover_tests(upf_datapath_internal_tests PROPERTIES TIMEOUT 60)

# A UE through the running compose lab (test_lab_smoke.cpp). Deliberately not registered with ctest:
# it needs `make lab-up`, not spawned NFs, and skips without LAB_AMF_N2.
add_executable(lab_smoke_tests test_lab_smoke.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(lab_smoke_tests PRIVATE
    sbi_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)

# ADR-0740: the SIMULATED OAM performance-data source (simulators/oam-pm). Service tests with a
# fake clock, its routes on an in-process HTTP/2 server, and the real binary on ports 28771-28772.
add_executable(oam_pm_simulator_tests test_oam_pm_simulator.cpp)
target_link_libraries(oam_pm_simulator_tests PRIVATE oam_pm_core GTest::gtest GTest::gtest_main)
add_dependencies(oam_pm_simulator_tests oam-pm)
target_compile_definitions(oam_pm_simulator_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    OAM_PM_PATH="$<TARGET_FILE:oam-pm>"
    OAM_PM_CONFIG="${CMAKE_SOURCE_DIR}/config/oam-pm.json")
gtest_discover_tests(oam_pm_simulator_tests PROPERTIES TIMEOUT 90)

# ADR-0741: the NWDAF's OAM data collection (TS 23.288 6.2.3.2) against the real simulators/oam-pm
# binary (ports 28781-28782) and Valkey (NWDAF_REDIS_URL).
add_executable(nwdaf_oam_collect_tests test_nwdaf_oam_collect.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/oam_collect.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/collection_store.cpp)
target_include_directories(nwdaf_oam_collect_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src)
target_link_libraries(nwdaf_oam_collect_tests PRIVATE oam_pm_core sa5_generated sbi_core
    redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_oam_collect_tests oam-pm)
target_compile_definitions(nwdaf_oam_collect_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    OAM_PM_PATH="$<TARGET_FILE:oam-pm>"
    OAM_PM_CONFIG="${CMAKE_SOURCE_DIR}/config/oam-pm.json"
    NWDAF_CONFIG="${CMAKE_SOURCE_DIR}/config/nwdaf.json")
gtest_discover_tests(nwdaf_oam_collect_tests PROPERTIES TIMEOUT 90)

# ADR-0742: QOS_SUSTAINABILITY from the collected OAM throughput (records built by the simulator's
# generator, ADR-0740, and the NWDAF collector's parser, ADR-0741). No processes, no network.
add_executable(nwdaf_qos_sustainability_tests test_nwdaf_qos_sustainability.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/qos_sustainability.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/oam_collect.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/collection_store.cpp)
target_include_directories(nwdaf_qos_sustainability_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src)
target_link_libraries(nwdaf_qos_sustainability_tests PRIVATE oam_pm_core sa5_generated sbi_generated
    sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
target_compile_definitions(nwdaf_qos_sustainability_tests PRIVATE
    OAM_PM_CONFIG="${CMAKE_SOURCE_DIR}/config/oam-pm.json"
    NWDAF_CONFIG="${CMAKE_SOURCE_DIR}/config/nwdaf.json")
gtest_discover_tests(nwdaf_qos_sustainability_tests PROPERTIES TIMEOUT 60)

# ADR-0743: USER_DATA_CONGESTION from the collected OAM throughput. No processes, no network.
add_executable(nwdaf_user_data_congestion_tests test_nwdaf_user_data_congestion.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/user_data_congestion.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/qos_sustainability.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/oam_collect.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/collection_store.cpp)
target_include_directories(nwdaf_user_data_congestion_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src)
target_link_libraries(nwdaf_user_data_congestion_tests PRIVATE oam_pm_core sa5_generated sbi_generated
    sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
target_compile_definitions(nwdaf_user_data_congestion_tests PRIVATE
    OAM_PM_CONFIG="${CMAKE_SOURCE_DIR}/config/oam-pm.json"
    NWDAF_CONFIG="${CMAKE_SOURCE_DIR}/config/nwdaf.json")
gtest_discover_tests(nwdaf_user_data_congestion_tests PROPERTIES TIMEOUT 60)

# ADR-0756: UE_COMMUNICATION from the UPF's USER_DATA_USAGE_MEASURES reports. No processes, no
# network.
add_executable(nwdaf_ue_communication_tests test_nwdaf_ue_communication.cpp
    test_nwdaf_dn_performance.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/dn_performance.cpp
    test_nwdaf_sm_congestion.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/sm_congestion.cpp
    test_nwdaf_dispersion.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/dispersion.cpp
    test_nwdaf_nsi_load.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/nsi_load.cpp
    test_nwdaf_movement_behaviour.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/movement_behaviour.cpp
    test_nwdaf_transfer_time.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/transfer_time.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/qos_sustainability.cpp
    test_nwdaf_signalling_storm.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/signalling_storm.cpp
    test_nwdaf_pdu_session_traffic.cpp ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/pdu_session_traffic.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/analytics.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src/ue_communication.cpp)
target_include_directories(nwdaf_ue_communication_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nwdaf/src)
target_link_libraries(nwdaf_ue_communication_tests PRIVATE sbi_generated sbi_core
    GTest::gtest GTest::gtest_main)
gtest_discover_tests(nwdaf_ue_communication_tests PROPERTIES TIMEOUT 60)

# ADR-0779: SpawnedProcess's bounded teardown (SIGTERM, wait, SIGKILL, test failure). Its own small
# binary with a helper child; no NF is spawned. The TIMEOUT bounds the run if the teardown ever
# goes back to an unbounded wait, which is what the first test would then do.
add_executable(spawn_guard_test_child spawn_guard_test_child.cpp)
add_executable(spawn_guard_tests test_spawn_guard.cpp)
target_link_libraries(spawn_guard_tests PRIVATE GTest::gtest GTest::gtest_main)
add_dependencies(spawn_guard_tests spawn_guard_test_child)
target_compile_definitions(spawn_guard_tests PRIVATE
    SPAWN_GUARD_TEST_CHILD_PATH="$<TARGET_FILE:spawn_guard_test_child>")
gtest_discover_tests(spawn_guard_tests PROPERTIES TIMEOUT 120)
# ADR-0794: the CAPIF core function, PR 1 (Provider and Invoker Management) -- a real capif process
# over TLS 1.3 HTTP/2. Needs Valkey (CAPIF_REDIS_URL) and scripts/gen-lab-pki.sh capif.
add_executable(capif_integration_tests test_capif.cpp test_capif_access.cpp
    test_capif_nef.cpp test_capif_owner_and_peers.cpp)
target_link_libraries(capif_integration_tests PRIVATE sbi_core OpenSSL::SSL OpenSSL::Crypto GTest::gtest GTest::gtest_main)
add_dependencies(capif_integration_tests capif nef uae vae ees)
target_compile_definitions(capif_integration_tests PRIVATE
    CAPIF_PATH="$<TARGET_FILE:capif>"
    NEF_PATH="$<TARGET_FILE:nef>"
    UAE_PATH="$<TARGET_FILE:uae>"
    VAE_PATH="$<TARGET_FILE:vae>"
    EES_PATH="$<TARGET_FILE:ees>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(capif_integration_tests PROPERTIES TIMEOUT 120)
# ADR-0803: the SMF's usage reporting arithmetic (header-only nfs/smf/src/usage_reporting.hpp).
# Its own small target: pure logic, no ports, no generated code.
add_executable(smf_usage_reporting_tests test_smf_usage_reporting.cpp)
target_include_directories(smf_usage_reporting_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(smf_usage_reporting_tests PRIVATE nf_config GTest::gtest GTest::gtest_main)
gtest_discover_tests(smf_usage_reporting_tests PROPERTIES TIMEOUT 30)
# ADR-0829: the CHF's CdrWriter through a Doris outage. Its own binary, so it builds without
# integration_tests.
add_executable(cdr_doris_outage_tests test_cdr_doris_outage.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_loader.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_journal.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_asn1.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/cdr_event_producer.cpp)
target_include_directories(cdr_doris_outage_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(cdr_doris_outage_tests PRIVATE
    tcap_core sbi_core unofficial::libmariadb RdKafka::rdkafka++ CURL::libcurl GTest::gtest GTest::gtest_main)
target_link_options(cdr_doris_outage_tests PRIVATE -Wl,--wrap=mysql_real_query)
gtest_discover_tests(cdr_doris_outage_tests PROPERTIES TIMEOUT 120)
# ADR-0826: an Update the CHF grants nothing on; real nrf, smf and pcf, scripted UPF and CHF.
add_executable(smf_no_grant_tests test_smf_no_grant.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/chf_requests.cpp)
target_include_directories(smf_no_grant_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(smf_no_grant_tests PRIVATE
    pfcp_core sbi_core nf_config GTest::gtest GTest::gtest_main)
add_dependencies(smf_no_grant_tests nrf smf pcf)
target_compile_definitions(smf_no_grant_tests PRIVATE
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)
gtest_discover_tests(smf_no_grant_tests PROPERTIES TIMEOUT 120)
# ADR-0830: the CHF's answer to an empty account; real nrf and chf, scripted BSS.
add_executable(chf_no_balance_tests test_chf_no_balance.cpp)
target_link_libraries(chf_no_balance_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(chf_no_balance_tests nrf chf)
target_compile_definitions(chf_no_balance_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)
gtest_discover_tests(chf_no_balance_tests PROPERTIES TIMEOUT 120)
# ADR-0833: policy counters that follow the subscriber's spending, CHF to PCF to SMF (N28, N7).
# The counter logic is compiled directly; the other test runs nrf, chf and pcf.
add_executable(spending_counter_tests test_policy_counter.cpp test_n28_spending_counters.cpp
    ${CMAKE_SOURCE_DIR}/nfs/chf/src/policy_counter.cpp)
target_include_directories(spending_counter_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/chf/src)
target_link_libraries(spending_counter_tests PRIVATE sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(spending_counter_tests nrf chf pcf)
target_compile_definitions(spending_counter_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
)
gtest_discover_tests(spending_counter_tests PROPERTIES TIMEOUT 120)
# ADR-0798: the NEF's UUAA mapping between Nnef_Authentication (TS29256) and Naf_Authentication
# (TS29255). Pure logic, no ports.
add_executable(nef_uav_auth_tests test_nef_uav_auth.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/uav_auth.cpp)
target_include_directories(nef_uav_auth_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(nef_uav_auth_tests PRIVATE sbi_core sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(nef_uav_auth_tests PROPERTIES TIMEOUT 60)

# ADR-0920: IMS events for an AF, N91 and N92. No ports.
add_executable(nef_ims_events_tests test_nef_ims_events.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/ims_events.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/stores.cpp)
target_include_directories(nef_ims_events_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(nef_ims_events_tests PRIVATE sbi_core sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(nef_ims_events_tests PROPERTIES TIMEOUT 60)

# ADR-1105: companies and calls. No ports.
add_executable(nef_ims_sessions_tests test_nef_ims_sessions.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/ims_sessions.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/discovery.cpp)
target_include_directories(nef_ims_sessions_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(nef_ims_sessions_tests PRIVATE ue_tracking sbi_core sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(nef_ims_sessions_tests PROPERTIES TIMEOUT 60)

# ADR-0937
add_executable(nef_analytics_exposure_tests test_nef_analytics_exposure.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/analytics_exposure.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/stores.cpp)
target_include_directories(nef_analytics_exposure_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/nef/src)
target_link_libraries(nef_analytics_exposure_tests PRIVATE sbi_core sbi_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(nef_analytics_exposure_tests PROPERTIES TIMEOUT 60)
add_executable(nef_analytics_e2e_tests test_nef_analytics_e2e.cpp)
target_link_libraries(nef_analytics_e2e_tests PRIVATE
    sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(nef_analytics_e2e_tests nrf nef nwdaf)
target_compile_definitions(nef_analytics_e2e_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nef_analytics_e2e_tests PROPERTIES TIMEOUT 300)
add_executable(nwdaf_sm_congestion_e2e_tests test_nwdaf_sm_congestion_e2e.cpp)
target_link_libraries(nwdaf_sm_congestion_e2e_tests PRIVATE
    sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_sm_congestion_e2e_tests nrf smf nwdaf oam-pm)
target_compile_definitions(nwdaf_sm_congestion_e2e_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    OAM_PM_PATH="$<TARGET_FILE:oam-pm>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nwdaf_sm_congestion_e2e_tests PROPERTIES TIMEOUT 300)

# ADR-1004: from the NSACF's counts through the NWDAF and the CHF to the price.
add_executable(nwdaf_charging_facts_tests test_nwdaf_charging_facts.cpp)
target_link_libraries(nwdaf_charging_facts_tests PRIVATE
    sbi_core redis++::redis++_static GTest::gtest GTest::gtest_main)
add_dependencies(nwdaf_charging_facts_tests nrf nwdaf chf smf)
target_compile_definitions(nwdaf_charging_facts_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NWDAF_PATH="$<TARGET_FILE:nwdaf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(nwdaf_charging_facts_tests PROPERTIES TIMEOUT 120)

# ADR-0921: the network time over the radio (N89) with scripted peers.
add_executable(time_distribution_tests test_time_distribution.cpp
    ${CMAKE_SOURCE_DIR}/nfs/tsctsf/src/asti.cpp ${CMAKE_SOURCE_DIR}/nfs/tsctsf/src/producer.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nef/src/time_distribution.cpp ${CMAKE_SOURCE_DIR}/nfs/nef/src/stores.cpp
    ${CMAKE_SOURCE_DIR}/nfs/pcf/src/access_time.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/am_policy.cpp)
target_link_libraries(time_distribution_tests PRIVATE sbi_core sbi_generated ngap_core ngap_generated GTest::gtest GTest::gtest_main)
gtest_discover_tests(time_distribution_tests PROPERTIES TIMEOUT 60)

# ADR-0796: the HSS (TS 29.563 Nhss_*). hss_store_tests compiles the HSS's store and vector code
# directly (no processes); hss_integration_tests runs nrf + hss.
add_executable(hss_store_tests test_hss_store.cpp test_hss_ims_store.cpp test_hss_ims_events.cpp
    ${CMAKE_SOURCE_DIR}/nfs/hss/src/ims_events.cpp
    ${CMAKE_SOURCE_DIR}/nfs/hss/src/ims_store.cpp
    ${CMAKE_SOURCE_DIR}/nfs/hss/src/hss_store.cpp
    ${CMAKE_SOURCE_DIR}/nfs/hss/src/av.cpp)
target_include_directories(hss_store_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/hss/src)
target_link_libraries(hss_store_tests PRIVATE sbi_core sbi_generated aka_crypto
    GTest::gtest GTest::gtest_main)
gtest_discover_tests(hss_store_tests PROPERTIES TIMEOUT 60)

add_executable(hss_integration_tests test_hss.cpp test_hss_ims.cpp)
target_link_libraries(hss_integration_tests PRIVATE sbi_core sbi_generated aka_crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(hss_integration_tests nrf hss)
target_compile_definitions(hss_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    HSS_PATH="$<TARGET_FILE:hss>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(hss_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0824, ADR-0832, ADR-0835: the S-CSCF (TS 24.229 5.4.1 to 5.4.5). scscf_registrar_tests drives the
# registrar and the reg event package with a scripted HSS (no processes); scscf_integration_tests runs nrf + hss + scscf.
add_executable(scscf_registrar_tests
    test_scscf_registrar.cpp test_scscf_reg_event.cpp test_scscf_calls.cpp
    test_scscf_as_registrations.cpp)
target_link_libraries(scscf_registrar_tests PRIVATE scscf_core GTest::gtest GTest::gtest_main)
target_compile_definitions(scscf_registrar_tests PRIVATE SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
gtest_discover_tests(scscf_registrar_tests PROPERTIES TIMEOUT 60)

# ADR-0841: the IMS-GWF with a scripted CHF and HSS (no processes).
add_executable(imsgwf_tests test_imsgwf.cpp)
target_link_libraries(imsgwf_tests PRIVATE imsgwf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(imsgwf_tests PROPERTIES TIMEOUT 60)

# ADR-0920: the IMS AS: data channels, event subscriptions and calls (no processes).
# ADR-0925: the DCSF's consent, and the DCSF's decision.
add_executable(imsas_tests test_imsas.cpp test_imsas_own_media.cpp)
target_link_libraries(imsas_tests PRIVATE imsas_core dcsf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(imsas_tests PROPERTIES TIMEOUT 60)

add_executable(scscf_integration_tests test_scscf.cpp)
target_link_libraries(scscf_integration_tests PRIVATE ims_sip sbi_core aka_crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(scscf_integration_tests nrf hss scscf)
target_compile_definitions(scscf_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    HSS_PATH="$<TARGET_FILE:hss>"
    SCSCF_PATH="$<TARGET_FILE:scscf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(scscf_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0825: the I-CSCF (TS 24.229 5.3). icscf_proxy_tests drives the proxy with a scripted HSS (no
# processes); icscf_integration_tests runs nrf + hss + scscf + icscf.
add_executable(icscf_proxy_tests test_icscf_proxy.cpp)
target_link_libraries(icscf_proxy_tests PRIVATE icscf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(icscf_proxy_tests PROPERTIES TIMEOUT 60)

add_executable(icscf_integration_tests test_icscf.cpp)
target_link_libraries(icscf_integration_tests PRIVATE ims_sip sbi_core aka_crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(icscf_integration_tests nrf hss scscf icscf)
target_compile_definitions(icscf_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    HSS_PATH="$<TARGET_FILE:hss>"
    SCSCF_PATH="$<TARGET_FILE:scscf>"
    ICSCF_PATH="$<TARGET_FILE:icscf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(icscf_integration_tests PROPERTIES TIMEOUT 120)

# ADR-0831, ADR-0835: the P-CSCF (TS 24.229 5.2, TS 33.203 7). pcscf_register_tests has no processes and no
# kernel; pcscf_integration_tests runs nrf + hss + scscf + icscf + pcscf (+ bsf + pcf for the QoS of
# calls, ADR-0838) with ipsec "off", and
# run_pcscf_ipsec.sh runs the same test with the kernel's IPsec between two containers.
add_executable(pcscf_register_tests test_pcscf_register.cpp test_pcscf_calls.cpp test_pcscf_media.cpp)
target_link_libraries(pcscf_register_tests PRIVATE pcscf_core GTest::gtest GTest::gtest_main)
gtest_discover_tests(pcscf_register_tests PROPERTIES TIMEOUT 60)

add_executable(pcscf_integration_tests test_pcscf.cpp)
target_link_libraries(pcscf_integration_tests PRIVATE data_channel pcscf_core sms_routing sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(pcscf_integration_tests nrf hss scscf icscf pcscf bsf pcf imsas nef dcsf mf udm ipsmgw mmtel)
target_compile_definitions(pcscf_integration_tests PRIVATE
    MMTEL_PATH="$<TARGET_FILE:mmtel>"
    NRF_PATH="$<TARGET_FILE:nrf>"
    HSS_PATH="$<TARGET_FILE:hss>"
    SCSCF_PATH="$<TARGET_FILE:scscf>"
    ICSCF_PATH="$<TARGET_FILE:icscf>"
    PCSCF_PATH="$<TARGET_FILE:pcscf>"
    BSF_PATH="$<TARGET_FILE:bsf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    IMSAS_PATH="$<TARGET_FILE:imsas>"
    DCSF_PATH="$<TARGET_FILE:dcsf>"
    MF_PATH="$<TARGET_FILE:mf>"
    UDM_PATH="$<TARGET_FILE:udm>"
    IPSMGW_PATH="$<TARGET_FILE:ipsmgw>"
    NEF_PATH="$<TARGET_FILE:nef>"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
gtest_discover_tests(pcscf_integration_tests PROPERTIES TIMEOUT 120)

# ADR-1106: who gets the SMS of a user, and which way it goes to the phone. No processes.
add_executable(sms_routing_tests test_sms_routing.cpp ${CMAKE_SOURCE_DIR}/nfs/udm/src/sms_way.cpp)
target_include_directories(sms_routing_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/udm/src)
target_link_libraries(sms_routing_tests PRIVATE ipsmgw_core sms_routing GTest::gtest GTest::gtest_main)
gtest_discover_tests(sms_routing_tests PROPERTIES TIMEOUT 60)

# ADR-0873: what the NFs keep for their next start, and the UPF's repeated Session Reports. The two
# ValkeyState tests need the Valkey of the AMF tests.
add_executable(state_recovery_tests test_state_recovery.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/charging_sessions.cpp
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src/registry.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/ue_context_store.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/report_sender.cpp)
target_include_directories(state_recovery_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src
    ${CMAKE_SOURCE_DIR}/nfs/nrf/src ${CMAKE_SOURCE_DIR}/nfs/amf/src ${CMAKE_SOURCE_DIR}/nfs/upf/src)
target_link_libraries(state_recovery_tests PRIVATE sbi_core pfcp_core nf_config
    redis++::redis++_static GTest::gtest GTest::gtest_main)
gtest_discover_tests(state_recovery_tests PROPERTIES TIMEOUT 60)

# ADR-0878, ADR-0881: the SMF's rules for an uplink classifier and for IPv6, read by the UPF's own
# code.
add_executable(uplink_classifier_tests test_uplink_classifier.cpp test_ipv6_session.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/neighbor_discovery.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/n4u.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/relay_rules.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/uplink_classifier.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/pcc_flows.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/downlink_rule.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/n9.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/downlink.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/uplink.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/sdf_classifier.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/usage_meter.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/traffic_endpoint.cpp)
target_include_directories(uplink_classifier_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/nfs/smf/src ${CMAKE_SOURCE_DIR}/nfs/upf/src)
target_link_libraries(uplink_classifier_tests PRIVATE
    sbi_generated pfcp_core spdlog::spdlog nlohmann_json::nlohmann_json GTest::gtest
    GTest::gtest_main)
gtest_discover_tests(uplink_classifier_tests PROPERTIES TIMEOUT 60)

# ADR-0929: 5G VN groups and N19; the SMF's rules for them, applied by the UPF's own code.
add_executable(vn_group_tests test_vn_groups.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/vn_groups.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/downlink_rule.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/vn.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/downlink.cpp
    ${CMAKE_SOURCE_DIR}/nfs/upf/src/sdf_classifier.cpp ${CMAKE_SOURCE_DIR}/nfs/upf/src/usage_meter.cpp)
target_include_directories(vn_group_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src
    ${CMAKE_SOURCE_DIR}/nfs/upf/src ${CMAKE_SOURCE_DIR}/libs/nf-config/include)
target_link_libraries(vn_group_tests PRIVATE
    sbi_generated pfcp_core spdlog::spdlog nlohmann_json::nlohmann_json GTest::gtest
    GTest::gtest_main)
gtest_discover_tests(vn_group_tests PROPERTIES TIMEOUT 60)

# ADR-0922: N16 and N16a, the messages between two SMFs, and a session of an I-SMF and an SMF.
add_executable(i_smf_tests test_n16.cpp test_i_smf.cpp test_offloading.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/offloading.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/n16.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/nas_5gsm_codec.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/ue_ip_pool.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/pcc_flows.cpp
    ${CMAKE_SOURCE_DIR}/nfs/smf/src/n2_sm_info.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/pdu_session_modification.cpp)
target_include_directories(i_smf_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/smf/src)
target_link_libraries(i_smf_tests PRIVATE sbi_generated sbi_core pfcp_core ngap_core ngap_generated
    GTest::gtest GTest::gtest_main)
add_dependencies(i_smf_tests nrf smf)
target_compile_definitions(i_smf_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(i_smf_tests PROPERTIES TIMEOUT 120)

# ADR-0856: the VoNR, VoLTE, 2G and 3G traffic generator, against the real nrf and chf.
add_executable(service_traffic_tests test_service_traffic.cpp)
target_link_libraries(service_traffic_tests PRIVATE service_traffic provisioning_store libpqxx::pqxx sbi_core GTest::gtest GTest::gtest_main)
add_dependencies(service_traffic_tests nrf chf udr udm smsf smsc)
target_compile_definitions(service_traffic_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    CHF_PATH="$<TARGET_FILE:chf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    SMSF_PATH="$<TARGET_FILE:smsf>"
    SMSC_PATH="$<TARGET_FILE:smsc>"
    SMSF_CONFIG_TEMPLATE="${CMAKE_SOURCE_DIR}/config/smsf.json"
    TRAFFIC_CONFIG="${CMAKE_SOURCE_DIR}/scripts/e2e-voice/service-traffic.json"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(service_traffic_tests PROPERTIES TIMEOUT 120)

# ADR-0857: the bundles and customers of the load run, through the real BSS and UDR.
add_executable(seed_bundles_tests test_seed_bundles.cpp)
target_link_libraries(seed_bundles_tests PRIVATE sbi_core libpqxx::pqxx GTest::gtest GTest::gtest_main)
add_dependencies(seed_bundles_tests nrf udr product-catalog subscriber-management balance-management provisioning)
target_compile_definitions(seed_bundles_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    PRODUCT_CATALOG_PATH="$<TARGET_FILE:product-catalog>"
    SUBSCRIBER_MANAGEMENT_PATH="$<TARGET_FILE:subscriber-management>"
    BALANCE_MANAGEMENT_PATH="$<TARGET_FILE:balance-management>"
    PROVISIONING_PATH="$<TARGET_FILE:provisioning>"
    SUBSCRIBERS_ROOT="/bss-api/subscriberManagement/v1"
    SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(seed_bundles_tests PROPERTIES TIMEOUT 180)

# ADR-0930: N26 between the AMF and an MME, which is the test's own.
add_executable(n26_tests test_n26.cpp ngap_test_gnb.cpp ue_nas_driver.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/n26.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/nas_codec.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/nas_algorithm_selection.cpp)
target_include_directories(n26_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(n26_tests PRIVATE
    gtpv2c_core sbi_core sbi_generated nf_config tbcd_core ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(n26_tests nrf udr udm ausf pcf amf)
target_compile_definitions(n26_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(n26_tests PROPERTIES TIMEOUT 300)

# ADR-0932: the AMF tells the NSSF its slices per tracking area (N22), with the real nrf, nssf and amf.
add_executable(amf_slice_availability_tests test_amf_slice_availability.cpp ngap_test_gnb.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/slice_availability.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/slice_admission.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_setup.cpp)
target_include_directories(amf_slice_availability_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(amf_slice_availability_tests PRIVATE
    sbi_core sbi_generated nf_config ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(amf_slice_availability_tests nrf nssf amf)
target_compile_definitions(amf_slice_availability_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(amf_slice_availability_tests PROPERTIES TIMEOUT 300)

# ADR-0935: a slice subnet from its order to a phone that uses it, with the real NFs.
add_executable(slice_management_integration_tests test_slice_management_e2e.cpp ngap_test_gnb.cpp ue_nas_driver.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_setup.cpp)
target_include_directories(slice_management_integration_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(slice_management_integration_tests PRIVATE
    mns_core sbi_core sbi_generated nf_config ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(slice_management_integration_tests nrf nssf nsacf udr udm ausf pcf amf nssms nsms provisioning)
target_compile_definitions(slice_management_integration_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    NSACF_PATH="$<TARGET_FILE:nsacf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    NSSMS_PATH="$<TARGET_FILE:nssms>"
    NSMS_PATH="$<TARGET_FILE:nsms>"
    PROVISIONING_PATH="$<TARGET_FILE:provisioning>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(slice_management_integration_tests PROPERTIES TIMEOUT 300)

# ADR-0933: an AMF hands a UE to one that serves its slice (TS 23.502 4.2.2.2.3), with two real AMFs.
add_executable(amf_reallocation_tests test_amf_reallocation.cpp ngap_test_gnb.cpp ue_nas_driver.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/udm_registration.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/amf_reallocation.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/ue_context_transfer.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/v2x.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/li_location.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/slice_admission.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_setup.cpp)
target_include_directories(amf_reallocation_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(amf_reallocation_tests PRIVATE
    li_core sbi_core sbi_generated nf_config ngap_core ngap_generated aka_crypto OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(amf_reallocation_tests nrf nssf udr udm ausf pcf amf)
target_compile_definitions(amf_reallocation_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    NSSF_PATH="$<TARGET_FILE:nssf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    AMF_PATH="$<TARGET_FILE:amf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(amf_reallocation_tests PROPERTIES TIMEOUT 300)

# UUAA-MM, TS 23.256 5.2.2: a drone, its USS and the core between them.
add_executable(uas_core_tests test_uas_core.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/uuaa.cpp ${CMAKE_SOURCE_DIR}/nfs/smf/src/uuaa.cpp ${CMAKE_SOURCE_DIR}/nfs/amf/src/slice_admission.cpp
    ${CMAKE_SOURCE_DIR}/nfs/amf/src/pdu_session_resource_setup.cpp)
target_include_directories(uas_core_tests PRIVATE ${CMAKE_SOURCE_DIR}/nfs/amf/src)
target_link_libraries(uas_core_tests PRIVATE uas_core sbi_core sbi_generated ngap_core
    ngap_generated aka_crypto GTest::gtest GTest::gtest_main)
gtest_discover_tests(uas_core_tests PROPERTIES TIMEOUT 60)

add_executable(drone_authentication_tests
    test_drone_authentication.cpp ngap_test_gnb.cpp ue_nas_driver.cpp)
target_link_libraries(drone_authentication_tests PRIVATE
    sbi_core pfcp_core ngap_core ngap_generated aka_crypto libpqxx::pqxx OpenSSL::SSL OpenSSL::Crypto
    GTest::gtest GTest::gtest_main)
add_dependencies(drone_authentication_tests nrf udr udm ausf pcf smf nef amf)
target_compile_definitions(drone_authentication_tests PRIVATE
    NRF_PATH="$<TARGET_FILE:nrf>"
    UDR_PATH="$<TARGET_FILE:udr>"
    UDM_PATH="$<TARGET_FILE:udm>"
    AUSF_PATH="$<TARGET_FILE:ausf>"
    PCF_PATH="$<TARGET_FILE:pcf>"
    SMF_PATH="$<TARGET_FILE:smf>"
    NEF_PATH="$<TARGET_FILE:nef>"
    AMF_PATH="$<TARGET_FILE:amf>"
    CONFIG_DIR="${CMAKE_SOURCE_DIR}/config"
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs")
gtest_discover_tests(drone_authentication_tests PROPERTIES TIMEOUT 300)

# ADR-1104: the data channels of calls.
add_executable(data_channel_tests test_data_channel.cpp)
target_link_libraries(data_channel_tests PRIVATE data_channel GTest::gtest GTest::gtest_main)
gtest_discover_tests(data_channel_tests PROPERTIES TIMEOUT 60)
add_executable(mf_tests test_mf.cpp)
target_link_libraries(mf_tests PRIVATE mf_core GTest::gtest GTest::gtest_main)
add_dependencies(mf_tests nrf mf)
target_compile_definitions(mf_tests PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs"
    CONFIG_TEMPLATES="${CMAKE_SOURCE_DIR}/config"
    NRF_PATH="$<TARGET_FILE:nrf>"
    MF_PATH="$<TARGET_FILE:mf>")
gtest_discover_tests(mf_tests PROPERTIES TIMEOUT 60)
