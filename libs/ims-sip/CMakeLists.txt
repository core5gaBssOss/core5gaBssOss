# The SIP layer shared by the P-CSCF, I-CSCF and S-CSCF (ADR-0823): reSIProcate (RFC 3261
# transactions, transports and parsing) behind one endpoint class, plus what reSIProcate lacks for
# IMS -- digest AKA (RFC 3310, RFC 4169) and access to P-Charging-Vector (RFC 7315).
find_package(OpenSSL REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(Threads REQUIRED)

# The overlay port (overlay-ports/resiprocate) installs libraries and headers, no CMake package.
find_path(RESIPROCATE_INCLUDE_DIR NAMES resip/stack/SipStack.hxx REQUIRED)
find_library(RESIPROCATE_RESIP_LIBRARY NAMES resip REQUIRED)
find_library(RESIPROCATE_RUTIL_LIBRARY NAMES rutil REQUIRED)
find_library(RESIPROCATE_ARES_LIBRARY NAMES resipares REQUIRED)

add_library(ims_sip STATIC
    src/charging_vector.cpp
    src/dialog.cpp
    src/digest_aka.cpp
    src/endpoint.cpp
    src/identity.cpp
    src/relay.cpp
    src/sip_json.cpp
    src/trusted_networks.cpp
)

target_include_directories(ims_sip PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_include_directories(ims_sip SYSTEM PUBLIC ${RESIPROCATE_INCLUDE_DIR})

target_link_libraries(ims_sip
    PUBLIC
        5gc_project_options
        ${RESIPROCATE_RESIP_LIBRARY}
        ${RESIPROCATE_RUTIL_LIBRARY}
        ${RESIPROCATE_ARES_LIBRARY}
        OpenSSL::SSL
        OpenSSL::Crypto
        Threads::Threads
        nlohmann_json::nlohmann_json
    PRIVATE
        aka_crypto
)

target_compile_features(ims_sip PUBLIC cxx_std_23)
