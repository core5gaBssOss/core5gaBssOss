# UE radio Capability Management Function (ADR-0909), reference points N55, N56 and N57.
find_package(redis++ CONFIG REQUIRED)
add_library(ucmf_core STATIC src/dictionary.cpp src/provisionings.cpp src/subscribers.cpp)
target_include_directories(ucmf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ucmf_core PUBLIC sbi_core sbi_generated aka_crypto tbcd_core nf_config
    redis++::redis++_static)

add_executable(ucmf src/main.cpp)
target_link_libraries(ucmf PRIVATE ucmf_core)
target_compile_definitions(ucmf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
