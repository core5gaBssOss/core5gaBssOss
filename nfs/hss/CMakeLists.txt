# HSS -- UDM-HSS interworking services, TS 23.632 / TS 29.563 Nhss_*, increment 1 (ADR-0796).
add_executable(hss src/main.cpp src/hss_store.cpp src/ims_store.cpp src/ims_api.cpp src/ims_events.cpp src/ims_repository.cpp src/gba_api.cpp src/av.cpp)
target_link_libraries(hss PRIVATE sbi_core sbi_generated aka_crypto nf_config)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(hss PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
