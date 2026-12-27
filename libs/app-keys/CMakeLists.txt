# ADR-0928: the keys that an application of the operator shares with a phone, from AKMA (N62) or
# GBA (N66). It was the akma-af's (ADR-0906, ADR-0911).
add_library(app_keys STATIC src/key_source.cpp)
target_include_directories(app_keys PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(app_keys PUBLIC 5gc_project_options sbi_core sbi_generated aka_crypto)
target_compile_features(app_keys PUBLIC cxx_std_23)
