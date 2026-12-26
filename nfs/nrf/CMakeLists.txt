find_package(redis++ CONFIG REQUIRED)
add_executable(nrf src/main.cpp src/registry.cpp src/nf_update.cpp src/discovery_authz.cpp src/token_authz.cpp src/profile_filter.cpp
    src/aiot_discovery.cpp src/form.cpp src/other_networks.cpp)
target_link_libraries(nrf PRIVATE sbi_core sbi_generated nf_config redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/nrf.json.
target_compile_definitions(nrf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
