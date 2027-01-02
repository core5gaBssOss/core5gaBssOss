find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(pcf src/main.cpp src/stores.cpp src/background_data.cpp src/v2x.cpp src/ue_policy_delivery.cpp src/dnn_policy.cpp src/media_policy.cpp src/bsf_bindings.cpp src/influence.cpp src/influence_service.cpp src/analytics.cpp src/access_policies.cpp src/access_time.cpp src/ue_policy_roaming.cpp src/serving_amf.cpp src/mbs_policies.cpp)
target_link_libraries(pcf PRIVATE sbi_core sbi_generated ngap_core ngap_generated nf_config mbs_policy redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/pcf.json.
target_compile_definitions(pcf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
