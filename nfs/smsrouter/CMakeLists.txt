# SMS router (ADR-1106): takes the SMS for our customers, so that nobody learns where they are.
add_executable(smsrouter src/main.cpp)
target_link_libraries(smsrouter PRIVATE sms_routing event_charging sbi_core sbi_generated nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(smsrouter PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
