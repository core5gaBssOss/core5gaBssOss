# ADR-1104: WebRTC data channels of IMS calls: SCTP over DTLS over UDP (RFC 8831, RFC 8261, RFC 8841).
# usrsctp (BSD-3-Clause) because the SCTP of the kernel cannot run inside DTLS.
find_package(unofficial-usrsctp CONFIG REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Boost REQUIRED COMPONENTS system)
find_package(spdlog CONFIG REQUIRED)
find_package(Threads REQUIRED)
add_library(media_certificate STATIC src/certificate.cpp)
target_include_directories(media_certificate PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(media_certificate PUBLIC OpenSSL::SSL OpenSSL::Crypto)
add_library(data_channel STATIC src/engine.cpp)
target_include_directories(data_channel PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(data_channel PUBLIC media_certificate Boost::system OpenSSL::SSL OpenSSL::Crypto Threads::Threads
    PRIVATE unofficial::usrsctp::usrsctp spdlog::spdlog)
