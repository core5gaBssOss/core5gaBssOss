#pragma once

#include <string>

namespace non3gpp {

// The program of an N3IWF ("n3iwf") or a TNGF ("tngf"): reads its configuration, opens the
// sockets and runs until SIGTERM.
int run_gateway(const std::string& name, bool trusted, const std::string& config_dir);

} // namespace non3gpp
