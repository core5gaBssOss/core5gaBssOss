# ADR-0740: SIMULATED OAM performance-data source (TS 23.288 6.2.3.2, OAM side) for the NWDAF's
# group C analytics. The library is what the tests drive in-process; the binary adds TLS, the
# config file and the notification sender.
add_library(oam_pm_core STATIC
    src/catalogue.cpp
    src/sim_config.cpp
    src/pm_generator.cpp
    src/oam_pm_service.cpp)
target_include_directories(oam_pm_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(oam_pm_core PUBLIC sbi_core sa5_generated)

add_executable(oam-pm src/main.cpp)
target_link_libraries(oam-pm PRIVATE oam_pm_core nf_config)
target_compile_definitions(oam-pm PRIVATE
    CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
