# Application data analytics enablement server (ADR-1078): load and performance of edge sites,
# applications and slices for application servers and the ECS.
find_package(redis++ CONFIG REQUIRED)
add_library(adaes_core STATIC src/core_data.cpp src/edge_load.cpp src/groups.cpp src/reporting.cpp src/usage.cpp)
target_include_directories(adaes_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(adaes_core
    PUBLIC sbi_core sbi_generated nf_config ue_tracking redis++::redis++_static)

add_executable(adaes src/main.cpp)
target_link_libraries(adaes PRIVATE adaes_core mns_core capif_aef)
target_compile_definitions(adaes PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
