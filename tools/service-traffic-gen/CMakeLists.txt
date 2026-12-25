# ADR-0856: charged VoNR, VoLTE, 2G and 3G calls and SMS against a CHF, over the IMS-GWF's Diameter Ro client
# and the CAP libraries the CHF itself decodes with.
add_library(service_traffic STATIC src/traffic.cpp src/sms_phones.cpp)
target_include_directories(service_traffic PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(service_traffic PUBLIC imsgwf_core cap_core tcap_core ss7_core tbcd_core sms_core sbi_core)
add_executable(service-traffic-gen src/main.cpp)
target_link_libraries(service-traffic-gen PRIVATE service_traffic)
