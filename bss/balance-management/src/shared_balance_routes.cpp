#include "sbi_core/json_body.hpp"

#include "shared_balances.hpp"

namespace balance_management {

using nlohmann::json;
using sbi_core::http2::Request;
using sbi_core::http2::Response;

namespace {

Response problem(int status, const char* title, const std::string& detail) {
    return sbi_core::http2::problem_response(status, title, detail, std::nullopt);
}

// What became of `what` ("purse" or "shared balance"), and `now`, how it looks after success.
template <typename Now>
Response answer(const SharedOutcome& outcome, int done, const char* what, const Now& now) {
    const auto why = outcome.error.value_or("");
    if (outcome.status == "completed") {
        const auto shown = now();
        return shown.has_value() ? Response::json(done, shown->dump())
                                 : problem(404, "Not Found", std::string("no such ") + what);
    }
    return outcome.status == "conflict" ? problem(409, "Conflict", why)
           : outcome.status == "notFound"
               ? problem(404, "Not Found", std::string("no such ") + what)
               : problem(400, "Bad Request", why);
}

// The body of a request as an object, handed to `work`.
template <typename Work> Response with_object(const Request& req, const Work& work) {
    const auto body = json::parse(req.body, nullptr, false);
    return body.is_object() ? work(body)
                            : problem(400, "Malformed JSON", "request body is not a JSON object");
}

} // namespace

void add_shared_balance_routes(sbi_core::http2::Server& server, SharedBalances& shared) {
    const std::string root = "/internal-balance/v1";
    server.add_route("POST", root + "/companyLimit", [&shared](const Request& req) {
        return with_object(req, [&](const json& body) {
            return answer(shared.set_company_limit(body), 200, "shared balance", [&] {
                return shared.company_limits(body.at("company").get<std::string>());
            });
        });
    });
    server.add_route("GET", root + "/companyLimit/{company}", [&shared](const Request& req) {
        return answer({.status = "completed", .error = {}}, 200, "shared balance", [&] {
            return shared.company_limits(req.path_params.at("company"));
        });
    });

    server.add_route("POST", root + "/purse", [&shared](const Request& req) {
        return with_object(req, [&](const json& body) {
            auto outcome = shared.open_purse(body);
            if (outcome.status == "notFound") { // the owner's balance, not the purse
                outcome.status = "rejected";
            }
            return answer(outcome, 201, "purse", [&] {
                return shared.purse(body.at("purse").get<std::string>());
            });
        });
    });
    server.add_route("GET", root + "/purse/{purse}", [&shared](const Request& req) {
        return answer({.status = "completed", .error = {}}, 200, "purse", [&] {
            return shared.purse(req.path_params.at("purse"));
        });
    });
    server.add_route("POST", root + "/purse/{purse}/close", [&shared](const Request& req) {
        const auto& purse = req.path_params.at("purse");
        return answer(shared.close_purse(purse), 200, "purse", [&] { return shared.purse(purse); });
    });
    using Change = SharedOutcome (SharedBalances::*)(const std::string&, const json&);
    for (const auto& [what, change] :
         {std::pair<const char*, Change>{"confirm", &SharedBalances::confirm_purse},
          {"members", &SharedBalances::change_purse_members}}) {
        server.add_route(
            "POST", root + "/purse/{purse}/" + what, [&shared, change](const Request& req) {
                return with_object(req, [&](const json& body) {
                    const auto& purse = req.path_params.at("purse");
                    return answer((shared.*change)(purse, body), 200, "purse", [&] {
                        return shared.purse(purse);
                    });
                });
            });
    }
}

} // namespace balance_management
