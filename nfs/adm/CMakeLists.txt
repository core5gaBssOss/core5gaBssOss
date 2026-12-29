# AIoT Data Management (ADR-0979): the device profiles and the keys of Ambient IoT devices,
# TS 29.369.
add_library(adm_core STATIC src/device_keys.cpp)
target_include_directories(adm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(adm_core PUBLIC aiot_core)

add_executable(adm src/main.cpp)
target_link_libraries(adm PRIVATE adm_core sbi_core sbi_generated nf_config)
target_compile_definitions(adm PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
