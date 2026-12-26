# Cell Broadcast Centre Function (ADR-0910), reference point N50.
find_package(redis++ CONFIG REQUIRED)
add_library(cbcf_core STATIC src/page_coding.cpp src/warnings.cpp src/distributor.cpp)
target_include_directories(cbcf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(cbcf_core PUBLIC sbi_core sbi_generated ngap_core ngap_generated nf_config
    redis++::redis++_static)

add_executable(cbcf src/main.cpp)
target_link_libraries(cbcf PRIVATE cbcf_core)
target_compile_definitions(cbcf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
