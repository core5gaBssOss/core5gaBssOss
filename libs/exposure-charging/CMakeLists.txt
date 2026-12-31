# ADR-0897, ADR-0996: charging of API calls of applications (TS 32.254 5.4), for the servers with such
# APIs. It was the NEF's.
add_library(exposure_charging STATIC src/exposure_charging.cpp)
target_include_directories(exposure_charging PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(exposure_charging PUBLIC 5gc_project_options sbi_core sbi_generated)
target_compile_features(exposure_charging PUBLIC cxx_std_23)
