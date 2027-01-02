# DCSF -- decides which IMS data channels a call may have, N72 (TS 23.228 Annex AC, TS 29.175;
# ADR-0925).
add_library(dcsf_core STATIC src/rights.cpp src/external.cpp src/applications.cpp)
target_include_directories(dcsf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(dcsf_core PUBLIC sbi_core aka_crypto media_certificate)

add_executable(dcsf src/main.cpp)
target_link_libraries(dcsf PRIVATE dcsf_core sbi_generated nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(dcsf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
