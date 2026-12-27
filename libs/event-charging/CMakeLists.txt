# ADR-0926: charging of one event at a time at the CHF (Nchf_ConvergedCharging), for the NFs whose
# service is over in a moment. It was the SMSF's (ADR-0848, ADR-0862).
add_library(event_charging STATIC src/event_charging.cpp)
target_include_directories(event_charging PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(event_charging PUBLIC 5gc_project_options sbi_core sbi_generated)
target_compile_features(event_charging PUBLIC cxx_std_23)
