# ADR-0978: following UEs with the monitoring events of the NEF, for the application enablers for
# drones (nfs/uae, whose it was) and for vehicles (nfs/vae).
find_package(LibXml2 REQUIRED)
add_library(ue_tracking STATIC src/areas.cpp src/locator.cpp src/mailbox.cpp src/positions.cpp src/report_rules.cpp src/resources.cpp
    src/tracker.cpp src/xml_element.cpp)
target_include_directories(ue_tracking PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(ue_tracking PUBLIC 5gc_project_options sbi_core nf_config
    PRIVATE LibXml2::LibXml2)
target_compile_features(ue_tracking PUBLIC cxx_std_23)
