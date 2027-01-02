# ADR-0912: the Non-Seamless WLAN Offload Function (TS 23.501 6.2.33), N60 and SWa'.
add_library(nswof_core STATIC src/swa.cpp src/swa_listener.cpp src/logins.cpp src/ausf_client.cpp)
target_include_directories(nswof_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nswof_core PUBLIC sbi_core sbi_generated aka_crypto diameter_core mns_core)

add_executable(nswof src/main.cpp)
target_link_libraries(nswof PRIVATE nswof_core nf_config)
target_compile_definitions(nswof PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
