# I-CSCF -- routing of registrations and incoming calls to the S-CSCF, TS 24.229 5.3 (ADR-0825).
add_library(icscf_core STATIC src/hss_client.cpp src/proxy.cpp src/scscf_selector.cpp)
target_include_directories(icscf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(icscf_core PUBLIC ims_sip sbi_core sbi_generated mns_core)

add_executable(icscf src/main.cpp)
target_link_libraries(icscf PRIVATE icscf_core nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(icscf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
