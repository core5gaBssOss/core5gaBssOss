# What the N3IWF and the TNGF share (TS 23.501 4.2.8, TS 24.502, TS 29.413; ADR-0887).
find_package(OpenSSL 3 REQUIRED)
find_package(spdlog CONFIG REQUIRED)
add_library(non3gpp_gateway STATIC
    src/gateway.cpp
    src/ipsec.cpp
    src/n2_messages.cpp
    src/radius.cpp
    src/user_plane.cpp
)
target_include_directories(non3gpp_gateway PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(non3gpp_gateway
    PUBLIC 5gc_project_options ike_core
    PRIVATE ngap_core ngap_generated pfcp_core spdlog::spdlog OpenSSL::Crypto)
target_compile_features(non3gpp_gateway PUBLIC cxx_std_23)

add_library(non3gpp_server STATIC src/server.cpp)
target_link_libraries(non3gpp_server PUBLIC non3gpp_gateway PRIVATE ngap_core nf_config sbi_core)
