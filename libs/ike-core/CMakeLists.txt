# IKEv2 (RFC 7296) with EAP-5G (TS 24.502 9.3.2) for the gateways of non-3GPP access (ADR-0887). The
# messages and the keys only: no sockets, no state machine.
find_package(OpenSSL 3 REQUIRED)
add_library(ike_core STATIC src/message.cpp src/crypto.cpp src/eap5g.cpp)
target_include_directories(ike_core PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(ike_core PUBLIC 5gc_project_options PRIVATE OpenSSL::Crypto)
target_compile_features(ike_core PUBLIC cxx_std_23)
