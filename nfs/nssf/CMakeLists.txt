find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(nssf src/main.cpp src/availability.cpp src/home_nssf.cpp src/selection.cpp src/slice_load.cpp src/stores.cpp src/target_amf.cpp)
target_link_libraries(nssf PRIVATE sbi_core sbi_generated nf_config mns_core redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/nssf.json.
target_compile_definitions(nssf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
