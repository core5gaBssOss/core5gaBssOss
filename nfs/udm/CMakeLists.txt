find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(udm src/main.cpp src/stores.cpp src/udr_auth_source.cpp src/map_client.cpp src/map_server.cpp src/li_poi.cpp src/deregistration_notice.cpp src/session_events.cpp src/suci.cpp src/af_identifiers.cpp src/sms_way.cpp)
target_link_libraries(udm PRIVATE sbi_core sbi_generated aka_crypto ss7_core tcap_core map_core tbcd_core nf_config li_core li_poi sms_routing redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/udm.json.
target_compile_definitions(udm PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
