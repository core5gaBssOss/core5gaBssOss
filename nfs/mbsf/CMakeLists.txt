# MBSF (ADR-1099): content providers plan their broadcasts here.
find_package(redis++ CONFIG REQUIRED)
add_library(mbsf_core STATIC src/schedule.cpp src/ingest_sessions.cpp)
target_include_directories(mbsf_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(mbsf_core PUBLIC sbi_core nf_config ue_tracking)

add_executable(mbsf src/main.cpp)
target_link_libraries(mbsf PRIVATE mbsf_core mns_core exposure_charging sbi_generated redis++::redis++_static)
target_compile_definitions(mbsf PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
