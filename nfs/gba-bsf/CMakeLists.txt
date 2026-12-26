# The bootstrapping server function of GBA (ADR-0911), reference points N65 to N68. Not the BSF of
# TS 23.503 (nfs/bsf), which binds PDU sessions to PCFs.
add_library(gba_bsf_core STATIC src/gba_keys.cpp src/subscribers.cpp src/bootstrapping.cpp
    src/naf_service.cpp src/ub_listener.cpp)
target_include_directories(gba_bsf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gba_bsf_core PUBLIC sbi_core sbi_generated aka_crypto)

add_executable(gba-bsf src/main.cpp)
target_link_libraries(gba-bsf PRIVATE gba_bsf_core nf_config)
target_compile_definitions(gba-bsf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
