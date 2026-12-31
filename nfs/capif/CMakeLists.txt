# CAPIF core function (CCF) -- TS 23.222 / TS 29.222 / TS 33.122 (ADR-0794). See src/main.cpp.
# capif_core: the request logic, certificate issuer and Valkey store, shared with the tests.
find_package(OpenSSL REQUIRED)
find_package(redis++ CONFIG REQUIRED)
add_library(capif_core STATIC src/capif_logic.cpp src/capif_access.cpp src/cert_issuer.cpp
    src/capif_store.cpp src/interconnect.cpp)
target_include_directories(capif_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(capif_core PUBLIC sbi_core sbi_generated capif_aef OpenSSL::Crypto redis++::redis++_static)

add_executable(capif src/main.cpp src/capif_access_routes.cpp
    src/capif_token_routes.cpp src/outbox.cpp)
target_link_libraries(capif PRIVATE capif_core sbi_core sbi_generated aka_crypto nf_config redis++::redis++_static)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(capif PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
