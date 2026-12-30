# VAE Server (ADR-0978): the application enabler for V2X, TS 29.486.
find_package(redis++ CONFIG REQUIRED)
add_executable(vae src/main.cpp)
target_link_libraries(vae PRIVATE sbi_core capif_aef sbi_generated nf_config ue_tracking redis++::redis++_static)
target_compile_definitions(vae PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
