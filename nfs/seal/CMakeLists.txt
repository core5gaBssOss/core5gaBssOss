# SEAL server (ADR-1088): groups, profiles and service data of vertical applications (VAL).
find_package(redis++ CONFIG REQUIRED)
add_library(seal_core STATIC src/events.cpp src/groups.cpp src/nef_lan.cpp src/val_services.cpp)
target_include_directories(seal_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(seal_core PUBLIC sbi_core sbi_generated nf_config ue_tracking redis++::redis++_static)

add_executable(seal src/main.cpp)
target_link_libraries(seal PRIVATE seal_core mns_core capif_aef exposure_charging)
target_compile_definitions(seal PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
