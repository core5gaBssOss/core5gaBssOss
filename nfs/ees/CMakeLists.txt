# Edge Enabler Server (ADR-0927): application servers register, phones find them; charging on N49.
find_package(redis++ CONFIG REQUIRED)
add_library(ees_core STATIC src/registrations.cpp src/discovery.cpp src/charging.cpp
    src/ecs_link.cpp src/load_reports.cpp src/overload.cpp src/clients.cpp src/cloud_servers.cpp src/contexts.cpp src/declarations.cpp src/moves.cpp src/places.cpp src/nef_api.cpp src/client_news.cpp src/group_servers.cpp src/influences.cpp src/qos_sessions.cpp src/identities.cpp src/watches.cpp)
target_include_directories(ees_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ees_core PUBLIC sbi_core sbi_generated nf_config ue_tracking redis++::redis++_static)

add_executable(ees src/main.cpp)
target_link_libraries(ees PRIVATE ees_core mns_core capif_aef)
target_compile_definitions(ees PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
