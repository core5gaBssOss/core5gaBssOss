# ADR-1095: the quality of a broadcast or multicast session from what the application asks for. The
# PCF decides it, or the MB-SMF by itself where there is no PCF for it (TS 23.247 7.1.1.2, step 13).
find_package(tl-expected CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
add_library(mbs_policy STATIC src/decision.cpp)
target_include_directories(mbs_policy PUBLIC include)
target_link_libraries(mbs_policy PUBLIC 5gc_project_options nlohmann_json::nlohmann_json tl::expected)
target_compile_features(mbs_policy PUBLIC cxx_std_23)
