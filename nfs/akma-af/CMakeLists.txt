# The operator's own AF that uses AKMA (ADR-0906), reference point N62.
add_library(akma_af_core STATIC src/digest_auth.cpp src/key_source.cpp)
target_include_directories(akma_af_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(akma_af_core PUBLIC sbi_core sbi_generated aka_crypto)

add_executable(akma-af src/main.cpp)
target_link_libraries(akma-af PRIVATE akma_af_core nf_config)
target_compile_definitions(akma-af PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
