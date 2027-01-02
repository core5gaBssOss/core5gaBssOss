find_package(redis++ CONFIG REQUIRED)
add_executable(nef src/main.cpp src/stores.cpp src/expiry.cpp src/li_poi.cpp src/qos_mapping.cpp src/monitoring_mapping.cpp src/influence.cpp src/ue_identity.cpp src/consent.cpp
    src/uav_auth.cpp src/slice_status.cpp src/ims_events.cpp src/time_distribution.cpp src/background_data.cpp src/area_count.cpp src/racs.cpp src/analytics_exposure.cpp src/ambient_iot.cpp src/vn_group_provision.cpp src/mbs_tmgi.cpp src/mbs_sessions.cpp src/mbs_broadcasts.cpp src/group_messages.cpp src/discovery.cpp src/ims_parameters.cpp src/ims_sessions.cpp)
target_link_libraries(nef PRIVATE sbi_core aka_crypto capif_aef exposure_charging sbi_generated nf_config ue_tracking li_core li_poi redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/nef.json.
target_compile_definitions(nef PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
