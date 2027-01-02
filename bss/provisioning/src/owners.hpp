#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <stdexcept>
#include <string>
#include <tl/expected.hpp>

// ADR-1084: customers and balances, asked of their owners. Provisioning has no right in their
// tables.
namespace provisioning {

// No usable answer: whether anything was done is not known. What is asked here may be asked again.
struct Unavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
    const sbi_core::http2::ClientRequest&)>;

class Owner {
public:
    // `root`: address and path in front of every call; `name`: for the log and the operator.
    Owner(Send send, std::string root, std::string name)
        : send_(std::move(send)), root_(std::move(root)), name_(std::move(name)) {}

    struct Reply {
        bool ok = false;     // 200
        int status = 0;      // or 400, 404, 409
        nlohmann::json body; // of a 200
        std::string why;     // of another one
    };
    // Throws Unavailable. A null body sends none. The parts of a path are to be encoded.
    Reply ask(const char* method, const std::string& path, const nlohmann::json& body = nullptr);

private:
    Send send_;
    std::string root_;
    std::string name_;
};

struct Owners {
    Owner customers; // subscriber-management, /internal-customer/v1
    Owner balances;  // balance-management, /internal-balance/v1
    Owners(const Send& send, const std::string& customers_url, const std::string& balances_url)
        : customers(send, customers_url + "/internal-customer/v1", "customer management"),
          balances(send, balances_url + "/internal-balance/v1", "balance management") {}
};

} // namespace provisioning
