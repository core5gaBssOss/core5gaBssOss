#pragma once

#include "sbi_core/http2_server.hpp"

#include <string>
#include <vector>

#include "function_tables.hpp"
#include "nodes.hpp"

namespace node_config {

// Who may do what is decided by the client certificate (mTLS, lab CA): a node reaches its own
// settings only, and only a service named in `operators` reads or changes those of others. Which
// person may do that, and that a second one approves it, is decided by that service, the console.
//
// All three must outlive the server.
void register_routes(sbi_core::http2::Server& server,
                     Nodes& nodes,
                     const std::vector<std::string>& operators);

// ADR-1112: the business tables of the functions, for the operators.
void register_table_routes(sbi_core::http2::Server& server,
                           FunctionTables& tables,
                           const std::vector<std::string>& operators);

} // namespace node_config
