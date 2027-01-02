# IP-SM-GW (ADR-1106): brings an SMS to a phone in the IMS, or else to its SMSF.
add_library(ipsmgw_core STATIC src/sip_delivery.cpp src/users.cpp src/ways.cpp)
target_include_directories(ipsmgw_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ipsmgw_core PUBLIC ims_sip sms_routing sbi_core sbi_generated)

add_executable(ipsmgw src/main.cpp)
target_link_libraries(ipsmgw PRIVATE ipsmgw_core nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(ipsmgw PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
