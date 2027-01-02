# Edge Configuration Server (ADR-1032): tells phones and edge enabler servers which EES to use.
find_package(redis++ CONFIG REQUIRED)
add_library(ecs_core STATIC src/overload.cpp src/partners.cpp src/provisioning.cpp src/subscriptions.cpp)
target_include_directories(ecs_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ecs_core
    PUBLIC sbi_core sbi_generated nf_config ue_tracking redis++::redis++_static)

add_executable(ecs src/main.cpp)
target_link_libraries(ecs PRIVATE ecs_core mns_core capif_aef)
target_compile_definitions(ecs PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
