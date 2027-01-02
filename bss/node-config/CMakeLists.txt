# ADR-1022: the settings of all nodes in one distributed place (an etcd cluster), and what each node
# reports about itself. Not a 3GPP NF.
find_package(libpqxx CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
# ADR-1053: which setting is in which column, inside the program. A string literal of C++ may be
# shorter than the file, so it goes in line by line; the compiler joins them.
set(tables_json ${CMAKE_CURRENT_SOURCE_DIR}/src/tables.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${tables_json})
file(READ ${tables_json} TABLES_JSON)
string(REPLACE "\n" "\n)json\"\nR\"json(" TABLES_JSON "${TABLES_JSON}")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/tables_json.hpp @ONLY CONTENT
"#pragma once
inline constexpr char kTablesJson[] = R\"json(@TABLES_JSON@)json\";
")
# ADR-1112: the declarations of the functions' business tables, in the same way.
file(GLOB function_tables CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/function_tables/*.json)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${function_tables})
set(FUNCTION_TABLES_JSON "")
foreach(one ${function_tables})
    file(READ ${one} content)
    string(APPEND FUNCTION_TABLES_JSON "${separator}${content}")
    set(separator ",")
endforeach()
string(REPLACE "\n" "\n)json\"\nR\"json(" FUNCTION_TABLES_JSON "${FUNCTION_TABLES_JSON}")
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/function_tables_json.hpp @ONLY CONTENT
"#pragma once
inline constexpr char kFunctionTablesJson[] = R\"json([@FUNCTION_TABLES_JSON@])json\";
")
add_library(node_config_store STATIC src/etcd.cpp src/nodes.cpp src/routes.cpp src/settings_tables.cpp
    src/function_tables.cpp)
target_link_libraries(node_config_store PUBLIC sbi_core nf_config aka_crypto libpqxx::pqxx OpenSSL::Crypto)
target_include_directories(node_config_store PUBLIC src PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

add_executable(node-config src/main.cpp)
target_link_libraries(node-config PRIVATE node_config_store)
target_compile_definitions(node-config PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
