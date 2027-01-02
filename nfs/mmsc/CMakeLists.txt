# ADR-0926: the MMSC -- the MMS Node of TS 32.270, charged on N100.
find_package(libpqxx CONFIG REQUIRED)
find_package(Boost REQUIRED COMPONENTS headers)
add_library(mmsc_core STATIC
    src/pdu.cpp src/charging.cpp src/store.cpp src/directory.cpp src/service.cpp src/mm1_listener.cpp)
# schema.sql is the one copy of the DDL (also migration 0001, ADR-0762): embedded here.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/schema.sql)
file(READ schema.sql MMSC_SCHEMA_SQL)
configure_file(src/schema_sql.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/schema_sql.hpp @ONLY)
target_include_directories(mmsc_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(mmsc_core PUBLIC
    sbi_core sbi_generated nf_config mns_core event_charging libpqxx::pqxx Boost::headers)

add_executable(mmsc src/main.cpp)
target_link_libraries(mmsc PRIVATE mmsc_core)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(mmsc PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
