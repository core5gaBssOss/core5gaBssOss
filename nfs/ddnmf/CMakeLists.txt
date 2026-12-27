# 5G DDNMF (ADR-0928): open 5G ProSe direct discovery on PC3a, charged on N48.
find_package(redis++ CONFIG REQUIRED)
find_package(LibXml2 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Boost REQUIRED COMPONENTS headers)
add_library(ddnmf_core STATIC
    src/codes.cpp src/messages.cpp src/charging.cpp src/entries.cpp src/service.cpp
    src/pc3a_listener.cpp)
target_include_directories(ddnmf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ddnmf_core
    PUBLIC sbi_core sbi_generated nf_config event_charging app_keys aka_crypto Boost::headers
           OpenSSL::SSL OpenSSL::Crypto redis++::redis++_static
    PRIVATE LibXml2::LibXml2)

add_executable(ddnmf src/main.cpp)
target_link_libraries(ddnmf PRIVATE ddnmf_core)
target_compile_definitions(ddnmf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
