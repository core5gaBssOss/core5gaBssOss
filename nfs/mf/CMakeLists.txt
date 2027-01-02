# MF (ADR-1104): the data channels of calls end here or go through.
add_library(mf_core STATIC src/http_lines.cpp src/media_contexts.cpp)
target_include_directories(mf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mf_core PUBLIC data_channel sbi_core sbi_generated)

add_executable(mf src/main.cpp)
target_link_libraries(mf PRIVATE mf_core sbi_generated nf_config)
target_compile_definitions(mf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
