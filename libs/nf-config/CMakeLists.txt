# nf-config: shared config-file loader (docs/DECISIONS.md ADR-0077, user-directed, mandatory) --
# no DB URL or connection/deployment parameter may be a hardcoded literal default in an NF's
# source file. The loader is header-only; the node's side of the central settings (ADR-1022) is a
# library that comes with it.
find_package(nlohmann_json CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(CURL REQUIRED)

add_library(nf_config INTERFACE)
target_include_directories(nf_config INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)
target_compile_features(nf_config INTERFACE cxx_std_23)

add_library(nf_config_agent STATIC src/databases.cpp src/live_settings.cpp src/node_agent.cpp)
target_include_directories(nf_config_agent PUBLIC include)
target_compile_features(nf_config_agent PUBLIC cxx_std_23)
target_link_libraries(nf_config_agent
    PUBLIC nlohmann_json::nlohmann_json spdlog::spdlog
    PRIVATE CURL::libcurl 5gc_project_options) # its sanitizers too: they must see all of a program

target_link_libraries(nf_config INTERFACE nlohmann_json::nlohmann_json nf_config_agent)
