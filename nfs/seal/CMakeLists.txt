# SEAL server (ADR-1088): groups, profiles and service data of vertical applications (VAL).
find_package(redis++ CONFIG REQUIRED)
add_library(seal_core STATIC
    src/answers.cpp src/background.cpp src/events.cpp src/groups.cpp src/identity_routes.cpp
    src/keys.cpp src/mailbox.cpp src/measurements.cpp src/nef_client.cpp src/nef_lan.cpp
    src/network_resources.cpp src/own_users.cpp src/phone_orders.cpp src/place_history.cpp
    src/place_reports.cpp src/place_routes.cpp src/place_service.cpp src/places.cpp src/quality.cpp
    src/resource_routes.cpp src/service_areas.cpp src/standing.cpp src/val_services.cpp)
target_include_directories(seal_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(seal_core PUBLIC sbi_core sbi_generated nf_config ue_tracking aka_crypto redis++::redis++_static)

add_executable(seal src/main.cpp)
target_link_libraries(seal PRIVATE seal_core mns_core capif_aef exposure_charging)
target_compile_definitions(seal PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
