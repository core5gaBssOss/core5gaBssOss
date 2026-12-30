# VAE Server (ADR-0978, ADR-0997): the application enabler for V2X, TS 29.486.
find_package(redis++ CONFIG REQUIRED)
add_library(vae_core STATIC
    src/service_routes.cpp src/services.cpp src/vae_info.cpp src/vehicles.cpp)
target_include_directories(vae_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vae_core
    PUBLIC sbi_core sbi_generated nf_config app_keys ue_tracking redis++::redis++_static)

add_executable(vae src/main.cpp)
target_link_libraries(vae PRIVATE vae_core capif_aef exposure_charging)
target_compile_definitions(vae PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
