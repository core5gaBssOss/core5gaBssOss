#pragma once

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <optional>
#include <string>

#include "nf_config/pg_pool.hpp"

// ADR-1083: the balances that several use: a company's, with the limits of its departments and
// employees, and purses. Operators and partners reach them through provisioning.
namespace balance_management {

// completed | rejected (an invalid request) | notFound | conflict; nothing is written but with the
// first.
struct SharedOutcome {
    std::string status;
    std::optional<std::string> error;
};

class SharedBalances {
public:
    SharedBalances(const std::string& conninfo, std::size_t pool_size)
        : pool_(conninfo, pool_size) {}

    // ADR-0987: how much of a company's shared balance a department or an employee may spend. Our
    // own API; writes the whole of it, so a repeat changes nothing:
    //   { "company": the shared balance, "party": a SUPI or the name of a department,
    //     "department"? (of an employee), "amount"? (absent: no limit of its own),
    //     "period"?: month|day|none }
    // An employee also becomes a member of the balance.
    SharedOutcome set_company_limit(const nlohmann::json& request);
    // Every department and employee with a row, and what each has used in its period; nullopt: no
    // such shared balance.
    std::optional<nlohmann::json> company_limits(const std::string& company);

    // ADR-1002: a purse, a shared balance with a purpose, filled from its owner's balance. Our own
    // API:
    //   { "purse": its name, "owner": the balance that pays (or "owners": [..], in equal parts),
    //     "amount", "members": [who uses it: a SUPI, or the name under which a partner is charged],
    //     "until"?: a time, "restTo"?: owners | members | a balance: who gets the rest,
    //     "repaidBy"?: a balance that pays back what was used (a loan),
    //     "payTo"? + "confirmBy"?: [..]: when all of them have confirmed, the rest goes to payTo }
    // Departments and limits are those of a company's balance (set_company_limit with "company" =
    // the purse).
    SharedOutcome open_purse(const nlohmann::json& request);
    // No new use from now on; the rest goes back when the running sessions have paid.
    SharedOutcome close_purse(const std::string& purse);
    SharedOutcome confirm_purse(const std::string& purse, const nlohmann::json& request);
    // {"add": [names]} or {"remove": [names]}
    SharedOutcome change_purse_members(const std::string& purse, const nlohmann::json& request);
    std::optional<nlohmann::json> purse(const std::string& purse);
    // Gives back the rest of every purse that has ended and of which nothing is held. Several
    // instances may do it at the same time.
    std::size_t end_purses();

private:
    nf_config::PgPool pool_;
};

// Our own API, so its errors are ProblemDetails without a `cause` (ADR-0612 Q5):
//   POST /internal-balance/v1/companyLimit, GET .../companyLimit/{company}
//   POST /internal-balance/v1/purse, GET .../purse/{purse}, POST .../purse/{purse}/close,
//   .../confirm and .../members
void add_shared_balance_routes(sbi_core::http2::Server& server, SharedBalances& shared);

} // namespace balance_management
