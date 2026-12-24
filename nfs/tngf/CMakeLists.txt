add_executable(tngf src/main.cpp)
target_link_libraries(tngf PRIVATE non3gpp_server)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(tngf PRIVATE CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
