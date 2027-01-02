# ADR-0844: the SMSC -- SMS-IWMSC, SMS-SC and SMS-GMSC over SBI (TS 23.540).
find_package(libpqxx CONFIG REQUIRED)
add_library(smsc_core STATIC src/tpdu.cpp src/text.cpp src/sc.cpp src/store.cpp src/gmsc.cpp)
# schema.sql is the one copy of the queue's DDL (also migration 0001, ADR-0762): embedded here.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/schema.sql)
file(READ schema.sql SMSC_SCHEMA_SQL)
configure_file(src/schema_sql.hpp.in ${CMAKE_CURRENT_BINARY_DIR}/generated/schema_sql.hpp @ONLY)
target_include_directories(smsc_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(smsc_core PUBLIC sbi_core sbi_generated nf_config sms_core sms_routing libpqxx::pqxx)

add_executable(smsc src/main.cpp)
target_link_libraries(smsc PRIVATE smsc_core)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
# CONFIG_DIR: docs/DECISIONS.md ADR-0077 -- separate checked-in config/smsc.json.
target_compile_definitions(smsc PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
