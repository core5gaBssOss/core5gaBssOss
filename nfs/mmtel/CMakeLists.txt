# MMTel enabler server (ADR-1108): applications start and change calls, TS 29.392.
find_package(redis++ CONFIG REQUIRED)
add_library(mmtel_core STATIC src/servers.cpp src/applications.cpp src/calls.cpp)
target_include_directories(mmtel_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mmtel_core PUBLIC sbi_core sbi_generated nf_config ue_tracking aka_crypto)

add_executable(mmtel src/main.cpp)
target_link_libraries(mmtel PRIVATE mmtel_core mns_core exposure_charging redis++::redis++_static)
target_compile_definitions(mmtel PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
