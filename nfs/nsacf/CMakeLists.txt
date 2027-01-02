find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(nsacf src/main.cpp src/stores.cpp src/hierarchy.cpp src/peers.cpp src/managed_slices.cpp)
target_link_libraries(nsacf PRIVATE sbi_core sbi_generated nf_config mns_core redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077/ADR-0273 -- checked-in config/nsacf.json.
target_compile_definitions(nsacf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
