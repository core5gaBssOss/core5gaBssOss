#include "owners.hpp"

#include <chrono>

namespace provisioning {

using nlohmann::json;

Owner::Reply Owner::ask(const char* method, const std::string& path, const json& body) {
    sbi_core::http2::ClientRequest req;
    req.method = method;
    req.url = root_ + path;
    req.headers.emplace("accept", "application/json");
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    req.timeout = std::chrono::seconds(12); // the owner gives up before
    const auto resp = send_(req);
    if (!resp.has_value()) {
        throw Unavailable("the " + name_ + " does not answer: " + resp.error());
    }
    auto answer = json::parse(resp->body, nullptr, false);
    const auto status = static_cast<int>(resp->status);
    if (status == 200 && !answer.is_discarded()) {
        return {.ok = true, .status = status, .body = std::move(answer), .why = {}};
    }
    if (status == 400 || status == 404 || status == 409) {
        return {.ok = false,
                .status = status,
                .body = nullptr,
                .why = answer.is_object() ? answer.value("detail", std::string()) : std::string()};
    }
    throw Unavailable("the " + name_ + " gave no usable answer, status " + std::to_string(status));
}

} // namespace provisioning
