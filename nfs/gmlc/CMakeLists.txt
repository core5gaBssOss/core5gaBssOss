find_package(libpqxx CONFIG REQUIRED)
find_package(redis++ CONFIG REQUIRED) # ADR-1111
add_executable(gmlc src/main.cpp src/stores.cpp src/clients.cpp src/location_requests.cpp)
target_link_libraries(gmlc PRIVATE sbi_core sbi_generated nf_config libpqxx::pqxx redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/gmlc.json.
target_compile_definitions(gmlc PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
