# ADR-0979: what an Ambient IoT device, the AIOTF and the ADM have in common.
add_library(aiot_core STATIC
    src/identity.cpp
    src/keys.cpp
    src/nas.cpp
)
target_include_directories(aiot_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(aiot_core PUBLIC 5gc_project_options aka_crypto)
target_compile_features(aiot_core PUBLIC cxx_std_23)
