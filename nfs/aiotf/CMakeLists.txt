# Ambient IoT Function (ADR-0981): inventories of and commands to Ambient IoT devices, TS 29.569.
add_library(aiotf_core STATIC src/operations.cpp src/saved_operations.cpp src/request.cpp)
target_include_directories(aiotf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(aiotf_core PUBLIC aiot_core ngap_core sbi_core nf_config)

find_package(redis++ CONFIG REQUIRED)
add_executable(aiotf src/main.cpp)
target_link_libraries(aiotf PRIVATE aiotf_core sbi_core sbi_generated nf_config redis++::redis++_static)
target_compile_definitions(aiotf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
