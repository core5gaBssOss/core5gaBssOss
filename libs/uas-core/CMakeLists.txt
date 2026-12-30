# What the AMF and the SMF share for the authentication of drones by their USS (UUAA, TS 23.256):
# the Service-level-AA container of NAS and the client of Nnef_Authentication.
add_library(uas_core STATIC src/service_level_aa.cpp src/uav_authentication.cpp)
target_include_directories(uas_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(uas_core PUBLIC 5gc_project_options sbi_core sbi_generated)
target_compile_features(uas_core PUBLIC cxx_std_23)
