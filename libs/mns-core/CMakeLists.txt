# ADR-0935: the management services of TS 28.532 (ProvMnS) for managed objects, and the life of
# network slices and slice subnets (TS 28.531), on DTOs generated from the SA5 YAML.
add_library(mns_core STATIC
    src/names.cpp src/objects.cpp src/prov_mns.cpp src/managed_function.cpp src/slice_producer.cpp)
target_include_directories(mns_core PUBLIC include)
target_link_libraries(mns_core PUBLIC sbi_core sa5_generated nf_config)
target_compile_features(mns_core PUBLIC cxx_std_23)
