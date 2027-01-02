# MBSTF (ADR-1098): takes files and streams of providers in and sends them to the MB-UPF.
find_package(redis++ CONFIG REQUIRED)
add_library(mbstf_core STATIC src/flute.cpp src/distribution.cpp src/dist_sessions.cpp src/content_source.cpp)
target_include_directories(mbstf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mbstf_core PUBLIC sbi_core sbi_generated nf_config ue_tracking)

add_executable(mbstf src/main.cpp)
target_link_libraries(mbstf PRIVATE mbstf_core mns_core redis++::redis++_static)
target_compile_definitions(mbstf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
