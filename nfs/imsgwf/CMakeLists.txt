# IMS-GWF -- online charging of IMS calls over Diameter Ro or Nchf (N45), a SIP application
# server on ISC (TS 32.260 4.3, 4.4, 5.3.2.2, 5.3.2.3, 5.4; ADR-0841, ADR-0904).
add_library(imsgwf_core STATIC src/gateway.cpp src/ro.cpp src/ro_client.cpp src/nchf_client.cpp
    src/identities.cpp)
target_include_directories(imsgwf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(imsgwf_core PUBLIC ims_sip sbi_core sbi_generated diameter_core mns_core)

add_executable(imsgwf src/main.cpp)
target_link_libraries(imsgwf PRIVATE imsgwf_core nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(imsgwf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
