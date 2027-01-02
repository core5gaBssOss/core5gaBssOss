# ADR-1106: what the SMS router, the IP-SM-GW and the SMS centre have in common (TS 29.577): the
# routing information of a user, the SMS in an SBI message, and the way to the SMSF.
add_library(sms_routing STATIC src/sms_routing.cpp)
target_include_directories(sms_routing PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_link_libraries(sms_routing PUBLIC 5gc_project_options sbi_core sbi_generated sms_core)
target_compile_features(sms_routing PUBLIC cxx_std_23)
