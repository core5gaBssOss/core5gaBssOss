# Management of network slice subnets of the 5G core (ADR-0935): TS 28.531, TS 28.532, TS 28.541.
find_package(redis++ CONFIG REQUIRED)
add_library(nssms_core STATIC src/core_subnet.cpp)
target_include_directories(nssms_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nssms_core PUBLIC mns_core)

add_executable(nssms src/main.cpp)
target_link_libraries(nssms PRIVATE nssms_core redis++::redis++_static)
target_compile_definitions(nssms PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
