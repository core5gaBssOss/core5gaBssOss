# What makes an NF with northbound APIs an API provider domain of CAPIF (TS 23.222 6.3.4 to 6.3.6):
# its API exposing, publishing and management functions. For the NEF, the UAE server, the VAE server
# and the EES. The scope of a CAPIF access token is shared with the CAPIF core function.
find_package(OpenSSL REQUIRED)
add_library(capif_aef STATIC
    src/scope.cpp src/policy.cpp src/ccf_client.cpp src/exposer.cpp)
target_include_directories(capif_aef PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(capif_aef PUBLIC 5gc_project_options sbi_core sbi_generated OpenSSL::Crypto)
target_compile_features(capif_aef PUBLIC cxx_std_23)
