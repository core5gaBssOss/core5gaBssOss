# UAE Server (ADR-0972): the application enabler for drones, TS 29.257.
find_package(redis++ CONFIG REQUIRED)
add_library(uae_core STATIC 
    src/drones.cpp src/management.cpp src/management_routes.cpp src/messages.cpp
    src/nearby.cpp src/routes.cpp src/uae_info.cpp)
target_include_directories(uae_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(uae_core 
    PUBLIC sbi_core sbi_generated nf_config app_keys ue_tracking redis++::redis++_static)

add_executable(uae src/main.cpp)
target_link_libraries(uae PRIVATE uae_core capif_aef exposure_charging)
target_compile_definitions(uae PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
