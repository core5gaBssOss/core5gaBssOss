# Network Slice-Specific and SNPN Authentication and Authorization Function (ADR-0907), reference
# points N58 and N59.
add_library(nssaaf_core STATIC src/aaa_client.cpp src/slice_logins.cpp src/withdrawals.cpp)
target_include_directories(nssaaf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nssaaf_core PUBLIC sbi_core sbi_generated aka_crypto non3gpp_gateway)

add_executable(nssaaf src/main.cpp)
target_link_libraries(nssaaf PRIVATE nssaaf_core nf_config)
target_compile_definitions(nssaaf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
