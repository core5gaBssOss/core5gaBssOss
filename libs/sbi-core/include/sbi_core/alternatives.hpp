#pragma once

#include "sbi_core/http2_client.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Another instance for a target that does not answer (ADR-0888; TS 23.501 6.3.1.0, TS 32.291
// SessionFailover). An NF whose config has `sbi_alternatives` knows the instances that share their
// state, such as two CHFs on the same Valkey and PostgreSQL. A request to one of them that gets no
// connection goes to the next one, and the later requests go there directly.
//
// A request that may have arrived is sent again only when that is safe: a method that is idempotent
// (RFC 9110 9.2.2), or an idempotency key (TS 29.500 5.2.8).
namespace sbi_core::http2::alternatives {

struct Group {
    std::vector<std::string> api_roots;
    // For the first try of a request that can be sent again; a host that is gone does not refuse.
    std::chrono::milliseconds answer_timeout{5000};
    std::atomic<std::size_t> current{0};
};

class Table {
public:
    // The JSON array of the setting:
    // [{"api_root": "https://chf-1:7784", "alternatives": ["https://chf-2:7784"],
    //   "answer_timeout_ms": 5000}]. Throws std::runtime_error when it is something else.
    explicit Table(const std::string& setting);

    struct Match {
        Group* group = nullptr;
        std::string rest; // of the URL, after the apiRoot
    };
    std::optional<Match> find(const std::string& url) const;

private:
    std::vector<std::unique_ptr<Group>> groups_;
};

// What `use` got last, before it SBI_ALTERNATIVES, set by nf_config::load. A Match of a table is
// good as long as the table.
std::shared_ptr<const Table> table();
void use(std::shared_ptr<const Table> table);

bool can_be_repeated(const ClientRequest& request);

} // namespace sbi_core::http2::alternatives
