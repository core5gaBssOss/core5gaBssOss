# ADR-1050: the parameters of a 5GS NAS message by their names in TS 24.501, for prices.
find_package(nlohmann_json CONFIG REQUIRED)

add_library(nas_json STATIC src/nas_json.cpp src/nas_messages.cpp)
target_include_directories(nas_json PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(nas_json PUBLIC 5gc_project_options nlohmann_json::nlohmann_json)
target_compile_features(nas_json PUBLIC cxx_std_23)
