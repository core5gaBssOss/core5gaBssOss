# MB-SMF (ADR-1094): group identities of multicast and broadcast services; ADR-1095: their
# sessions; ADR-1096: broadcasting at the AMFs.
find_package(redis++ CONFIG REQUIRED)
add_library(mbsmf_core STATIC src/tmgis.cpp src/sessions.cpp src/policy_control.cpp src/broadcasts.cpp
    src/qos_flows.cpp src/n4mb.cpp src/user_plane.cpp
    src/session_charging.cpp)
target_include_directories(mbsmf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mbsmf_core PUBLIC sbi_core sbi_generated nf_config ue_tracking mbs_policy ngap_core pfcp_core redis++::redis++_static)

add_executable(mbsmf src/main.cpp)
target_link_libraries(mbsmf PRIVATE mbsmf_core mns_core)
target_compile_definitions(mbsmf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
