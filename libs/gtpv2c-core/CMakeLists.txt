# GTPv2-C (TS 29.274): the header, the information elements and the MM context of N26 (ADR-0930).
# A codec only; who uses it has the UDP socket.
add_library(gtpv2c_core STATIC src/message.cpp src/mm_context.cpp)
target_include_directories(gtpv2c_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(gtpv2c_core PUBLIC 5gc_project_options)
target_compile_features(gtpv2c_core PUBLIC cxx_std_23)
