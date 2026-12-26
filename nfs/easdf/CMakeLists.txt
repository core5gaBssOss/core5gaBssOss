# ADR-0913: the Edge Application Server Discovery Function (TS 23.501 6.2.23, TS 23.548), N88.
add_library(easdf_core STATIC src/dns.cpp src/resolver.cpp src/dns_server.cpp)
target_include_directories(easdf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(easdf_core PUBLIC sbi_core sbi_generated)

add_executable(easdf src/main.cpp)
target_link_libraries(easdf PRIVATE easdf_core nf_config)
target_compile_definitions(easdf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
