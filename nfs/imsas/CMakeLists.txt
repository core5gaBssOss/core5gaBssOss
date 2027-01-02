# IMS AS -- watches the IMS data channels of calls and reports them, N71 and N92, and asks
# the DCSF about them (TS 23.228 Annexes AC and AD, TS 29.175; ADR-0920, ADR-0925).
add_library(imsas_core STATIC src/channels.cpp src/events.cpp src/calls.cpp src/control.cpp
    src/dcsf_client.cpp src/api.cpp src/caller_cards.cpp src/own_media.cpp src/sessions.cpp src/mf_client.cpp)
target_include_directories(imsas_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(imsas_core PUBLIC ims_sip sbi_core sbi_generated aka_crypto)

add_executable(imsas src/main.cpp)
target_link_libraries(imsas PRIVATE imsas_core nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(imsas PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
