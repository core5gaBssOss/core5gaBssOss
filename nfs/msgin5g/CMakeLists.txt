# MSGin5G server (ADR-1107): messages between applications and devices.
find_package(redis++ CONFIG REQUIRED)
add_library(msgin5g_core STATIC src/directory.cpp src/exchange.cpp src/registrations.cpp src/topics.cpp)
target_include_directories(msgin5g_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(msgin5g_core PUBLIC sbi_core sbi_generated nf_config ue_tracking)

add_executable(msgin5g src/main.cpp)
target_link_libraries(msgin5g PRIVATE msgin5g_core mns_core exposure_charging redis++::redis++_static)
target_compile_definitions(msgin5g PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
