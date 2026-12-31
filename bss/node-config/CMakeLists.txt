# ADR-1022: the settings of all nodes in one distributed place (an etcd cluster), and what each node
# reports about itself. Not a 3GPP NF.
add_library(node_config_store STATIC src/etcd.cpp src/nodes.cpp src/routes.cpp)
target_link_libraries(node_config_store PUBLIC sbi_core nf_config aka_crypto)
target_include_directories(node_config_store PUBLIC src)

add_executable(node-config src/main.cpp)
target_link_libraries(node-config PRIVATE node_config_store)
target_compile_definitions(node-config PRIVATE CERTS_DIR="${CMAKE_SOURCE_DIR}/certs" CONFIG_DIR="${CMAKE_SOURCE_DIR}/config")
