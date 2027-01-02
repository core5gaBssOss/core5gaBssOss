#include "mbs_policies.hpp"

#include "sbi_core/json_body.hpp"

#include <utility>

namespace pcf {

using nlohmann::json;

MbsDecisions::MbsDecisions(const json& settings) : rules_(mbs_policy::rules_of(settings)) {}

void MbsDecisions::take(const json& settings) {
    auto rules = mbs_policy::rules_of(settings);
    const std::lock_guard lock(mutex_);
    rules_ = std::move(rules);
}

tl::expected<json, sbi_core::http2::Response> MbsDecisions::decide(const json& with_service) const {
    if (!with_service.contains("mbsServInfo")) {
        return json();
    }
    const std::lock_guard lock(mutex_);
    return mbs_policy::decide(rules_, with_service.at("mbsServInfo")).map_error([](const auto& no) {
        return sbi_core::http2::problem_response(
            no.status, no.status == 400 ? "Bad Request" : "Forbidden", no.why, no.cause);
    });
}

} // namespace pcf
