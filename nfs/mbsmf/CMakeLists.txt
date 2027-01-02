# MB-SMF (ADR-1094): group identities of multicast and broadcast services.
find_package(redis++ CONFIG REQUIRED)
add_library(mbsmf_core STATIC src/tmgis.cpp)
target_include_directories(mbsmf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mbsmf_core PUBLIC sbi_core nf_config redis++::redis++_static)

add_executable(mbsmf src/main.cpp)
target_link_libraries(mbsmf PRIVATE mbsmf_core sbi_generated mns_core)
target_compile_definitions(mbsmf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
