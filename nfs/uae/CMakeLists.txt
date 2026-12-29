# UAE Server (ADR-0972): the application enabler for drones, TS 29.257.
find_package(redis++ CONFIG REQUIRED)
add_library(uae_core STATIC src/nearby.cpp src/positions.cpp src/resources.cpp src/tracker.cpp)
target_include_directories(uae_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(uae_core PUBLIC sbi_core sbi_generated nf_config redis++::redis++_static)

add_executable(uae src/main.cpp)
target_link_libraries(uae PRIVATE uae_core)
target_compile_definitions(uae PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
