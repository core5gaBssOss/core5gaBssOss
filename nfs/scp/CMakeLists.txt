find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(scp src/main.cpp src/relay.cpp src/stores.cpp)
target_link_libraries(scp PRIVATE sbi_core sbi_generated nf_config redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/scp.json.
target_compile_definitions(scp PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
