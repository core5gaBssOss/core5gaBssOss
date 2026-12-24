add_executable(n3iwf src/main.cpp)
target_link_libraries(n3iwf PRIVATE non3gpp_server)
# See nfs/hello-nf/CMakeLists.txt for why this is a compile-time absolute path.
target_compile_definitions(n3iwf PRIVATE CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
