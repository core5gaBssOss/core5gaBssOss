# Message gateways of MSGin5G (ADR-1107): SMS phones, other devices, and broadcast.
find_package(redis++ CONFIG REQUIRED)
add_library(msggw_core STATIC src/gateway.cpp)
target_include_directories(msggw_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(msggw_core PUBLIC sbi_core sbi_generated nf_config ue_tracking)

add_executable(msggw src/main.cpp)
target_link_libraries(msggw PRIVATE msggw_core mns_core redis++::redis++_static)
target_compile_definitions(msggw PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
