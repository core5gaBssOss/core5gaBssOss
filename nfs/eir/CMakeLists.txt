find_package(libpqxx CONFIG REQUIRED) # ADR-1112
add_executable(eir src/main.cpp src/equipment_lists.cpp src/devices.cpp)
target_link_libraries(eir PRIVATE sbi_core sbi_generated nf_config libpqxx::pqxx)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/eir.json.
target_compile_definitions(eir PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
