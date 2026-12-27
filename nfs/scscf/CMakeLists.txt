# S-CSCF -- IMS registration, authentication and deregistration, TS 24.229 5.4.1 (ADR-0824), and the
# registration-state event package, 5.4.2.1 (ADR-0832); calls, 5.4.3 (ADR-0835).
add_library(scscf_core STATIC src/calls.cpp src/filter_criteria.cpp src/as_registrations.cpp src/registrar.cpp src/reg_event.cpp src/hss_client.cpp)
target_include_directories(scscf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(scscf_core PUBLIC ims_sip sbi_core sbi_generated aka_crypto)

add_executable(scscf src/main.cpp)
target_link_libraries(scscf PRIVATE scscf_core nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(scscf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
