# Management of network slices (ADR-0936): TS 28.531, TS 28.532, TS 28.541.
find_package(redis++ CONFIG REQUIRED)
add_library(nsms_core STATIC src/end_to_end_slices.cpp)
target_include_directories(nsms_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(nsms_core PUBLIC mns_core)

add_executable(nsms src/main.cpp)
target_link_libraries(nsms PRIVATE nsms_core redis++::redis++_static)
target_compile_definitions(nsms PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
