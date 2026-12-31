# P-CSCF -- the UE's entry to the IMS: registration, calls and the IPsec towards the UE, TS 24.229 5.2
# and TS 33.203 (ADR-0831, ADR-0835), and the QoS of calls from the PCF (ADR-0838).
find_package(LibXml2 REQUIRED)

add_library(pcscf_core STATIC
    src/associations.cpp
    src/call_proxy.cpp
    src/esp_keys.cpp
    src/kernel_ipsec.cpp
    src/media.cpp
    src/media_policy.cpp
    src/reg_watch.cpp
    src/register_proxy.cpp
    src/sec_agree.cpp
    src/told_messages.cpp
)
target_include_directories(pcscf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(pcscf_core PUBLIC ims_sip sbi_core aka_crypto PRIVATE LibXml2::LibXml2)

add_executable(pcscf src/main.cpp)
target_link_libraries(pcscf PRIVATE pcscf_core sbi_generated nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(pcscf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
