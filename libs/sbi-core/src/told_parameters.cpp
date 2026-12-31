#include "sbi_core/told_parameters.hpp"

#include "sbi_core/multipart.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <regex>
#include <set>
#include <stdexcept>
#include <string_view>

namespace sbi_core {

using nlohmann::json;

namespace {

constexpr std::array<std::string_view, 6> kSources{
    "request:", "response:", "path:", "query:", "header:", "message:"};
constexpr const char* kUe = "ue";
constexpr std::size_t kMostRules = 200;
constexpr std::size_t kLongestValue = 200; // the CHF takes 256 octets of JSON
// A price has to wait for what is told first, but not for long.
constexpr std::chrono::milliseconds kAtMost{500};

bool is_source(std::string_view text) {
    return std::ranges::any_of(kSources,
                               [&](std::string_view one) { return text.starts_with(one); });
}

void check_source(const std::string& source, const std::string& where) {
    const auto rest = source.substr(source.find(':') + 1);
    if (source.starts_with("request:") || source.starts_with("response:") ||
        source.starts_with("message:")) {
        try {
            if (rest.empty()) {
                throw std::runtime_error("empty");
            }
            static_cast<void>(json::json_pointer(rest));
        } catch (const std::exception&) {
            throw std::runtime_error(where + ": no JSON pointer: " + rest);
        }
    } else if (rest.empty()) {
        throw std::runtime_error(where + ": the name is missing");
    }
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

// The JSON of a body, also of the first part of a multipart one (TS 29.500 5.2.2.2 on binary data).
json body_of(const std::multimap<std::string, std::string>& headers, const std::string& body) {
    const auto type = headers.find("content-type");
    if (type != headers.end() && multipart::is_multipart_related(type->second)) {
        const auto parts = multipart::parse(type->second, body);
        return parts.has_value() && !parts->empty()
                   ? json::parse(parts->front().body, nullptr, false)
                   : json();
    }
    return json::parse(body, nullptr, false);
}

} // namespace

std::vector<ToldParameter> parse_told_parameters(const json& setting) {
    static const std::regex kOperation(R"(^(GET|POST|PUT|PATCH|DELETE) (/\S+)$)");
    static const std::regex kMessage(R"(^([A-Z0-9]{2,8}) ([A-Za-z0-9_-]{1,80})$)");
    static const std::regex kFact("^[A-Za-z0-9._-]{1,64}$");      // as the CHF has it
    static const std::regex kSubject("^[A-Za-z0-9._@-]{1,128}$"); // likewise
    static const std::set<std::string> kKnown{
        "operation", "parameter", "subject", "fact", "forget_after_minutes", "first"};
    std::vector<ToldParameter> out;
    if (!setting.is_object()) {
        throw std::runtime_error("told_parameters is no object");
    }
    const auto rules = setting.value("rules", json::array());
    if (!rules.is_array() || rules.size() > kMostRules) {
        throw std::runtime_error("told_parameters: rules is a list of at most 200");
    }
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto where = "told_parameters: rule " + std::to_string(i + 1);
        const auto& rule = rules[i];
        if (!rule.is_object()) {
            throw std::runtime_error(where + " is no object");
        }
        for (const auto& [key, value] : rule.items()) {
            if (!kKnown.contains(key)) {
                throw std::runtime_error(where + ": there is no " + key);
            }
        }
        const auto text = [&](const char* key) {
            const auto it = rule.find(key);
            if (it == rule.end() || !it->is_string()) {
                throw std::runtime_error(where + ": " + key + " is missing or no text");
            }
            return it->get<std::string>();
        };
        ToldParameter one;
        const auto operation = text("operation");
        std::smatch parts;
        const bool is_message = !std::regex_match(operation, parts, kOperation);
        if (is_message && !std::regex_match(operation, parts, kMessage)) {
            throw std::runtime_error(where + ": operation is a method and a path, or a protocol and"
                                             " a message");
        }
        one.method = parts[1];
        one.route = parts[2];
        one.parameter = text("parameter");
        if (!is_source(one.parameter)) {
            throw std::runtime_error(
                where +
                ": parameter begins with request:, response:, path:, query:, header: or message:");
        }
        check_source(one.parameter, where + ": parameter");
        one.subject = text("subject");
        if (is_source(one.subject)) {
            check_source(one.subject, where + ": subject");
        } else if (!std::regex_match(one.subject, kSubject)) {
            throw std::runtime_error(where + ": subject is neither a parameter nor a name");
        }
        for (const auto* source : {&one.parameter, &one.subject}) {
            if (is_source(*source) && source->starts_with("message:") != is_message) {
                throw std::runtime_error(where + ": " + *source + " does not go with " + operation);
            }
        }
        if (one.subject == kUe && !is_message) {
            throw std::runtime_error(where + ": the subject ue is for a message only");
        }
        one.fact = text("fact");
        if (!std::regex_match(one.fact, kFact)) {
            throw std::runtime_error(where + ": fact has 1..64 of A-Z a-z 0-9 . _ -");
        }
        if (const auto it = rule.find("forget_after_minutes"); it != rule.end()) {
            if (!it->is_number_integer() || it->get<std::int64_t>() < 1 ||
                it->get<std::int64_t>() > 525600) {
                throw std::runtime_error(where + ": forget_after_minutes is 1 to 525600");
            }
            one.forget_after = std::chrono::minutes(it->get<std::int64_t>());
        }
        if (const auto it = rule.find("first"); it != rule.end()) {
            if (!it->is_boolean()) {
                throw std::runtime_error(where + ": first is true or false");
            }
            one.first = it->get<bool>();
        }
        if (one.first && is_message) {
            throw std::runtime_error(where + ": first is for an operation of HTTP only");
        }
        if (one.first &&
            (one.parameter.starts_with("response:") || one.subject.starts_with("response:"))) {
            throw std::runtime_error(where + ": what is in the response cannot be told first");
        }
        out.push_back(std::move(one));
    }
    return out;
}

json parameter_of(const std::string& source,
                  const http2::Request& request,
                  const json& request_body,
                  const json& response_body) {
    const auto name = source.substr(source.find(':') + 1);
    const auto named = [](const auto& map, const std::string& key) {
        const auto it = map.find(key);
        return it == map.end() ? json() : json(it->second);
    };
    json value;
    if (source.starts_with("path:")) {
        value = named(request.path_params, name);
    } else if (source.starts_with("query:")) {
        value = named(request.query_params, name);
    } else if (source.starts_with("header:")) {
        value = named(request.headers, lower(name));
    } else {
        const auto& body = source.starts_with("response:") ? response_body : request_body;
        const json::json_pointer pointer(name);
        if (body.is_structured() && body.contains(pointer)) {
            value = body.at(pointer);
        }
    }
    if (value.is_object() && value.contains("sst") && value.at("sst").is_number_integer()) {
        auto slice = "slice-" + value.at("sst").dump();
        if (value.contains("sd") && value.at("sd").is_string()) {
            slice += "-" + lower(value.at("sd").get<std::string>());
        }
        return slice;
    }
    if (value.is_structured() ||
        (value.is_string() && value.get_ref<const std::string&>().size() > kLongestValue)) {
        return {};
    }
    return value;
}

std::shared_ptr<ToldParameters> ToldParameters::make(const json& setting,
                                                     const std::string& nrf_base,
                                                     const std::string& nf_instance_id,
                                                     const http2::TlsConfig& tls) {
    auto rules = parse_told_parameters(setting);
    if (rules.empty()) {
        return nullptr;
    }
    json to_chf = setting;
    to_chf.erase("rules");
    to_chf["enabled"] = true;
    auto transport = parse_charging_facts(to_chf);
    if (!transport.has_value()) {
        throw std::runtime_error("told_parameters: " + transport.error());
    }
    if (nrf_base.empty()) {
        throw std::runtime_error("told_parameters: nrf_base_url is missing");
    }
    if (nf_instance_id.empty()) {
        throw std::runtime_error("told_parameters: this server has no identity at the NRF");
    }
    return std::make_shared<ToldParameters>(
        std::move(rules),
        std::make_unique<ChargingFacts>(
            std::move(*transport), "told_parameters", nf_instance_id, nrf_base, tls));
}

ToldParameters::ToldParameters(std::vector<ToldParameter> rules,
                               std::unique_ptr<ChargingFacts> facts)
    : rules_(std::move(rules)), facts_(std::move(facts)) {}

void ToldParameters::tell(const ToldParameter& rule, const json& subject, json value) const {
    const auto until = rule.forget_after.has_value()
                           ? std::optional(std::chrono::system_clock::now() + *rule.forget_after)
                           : std::nullopt;
    facts_->tell(subject.is_string() ? subject.get<std::string>() : subject.dump(),
                 rule.fact,
                 std::move(value),
                 until);
}

bool ToldParameters::wants(const std::string& protocol) const {
    return std::ranges::any_of(rules_,
                               [&](const ToldParameter& rule) { return rule.method == protocol; });
}

bool ToldParameters::wants(const std::string& protocol, const std::string& message) const {
    return std::ranges::any_of(rules_, [&](const ToldParameter& rule) {
        return rule.method == protocol && rule.route == message;
    });
}

void ToldParameters::tell_message(const std::string& protocol,
                                  const std::string& message,
                                  const json& content,
                                  const std::string& ue) const {
    const http2::Request none;
    for (const auto& rule : rules_) {
        if (rule.method != protocol || rule.route != message) {
            continue;
        }
        const auto subject = rule.subject == kUe ? json(ue)
                             : is_source(rule.subject)
                                 ? parameter_of(rule.subject, none, content, {})
                                 : json(rule.subject);
        auto value = parameter_of(rule.parameter, none, content, {});
        if (!subject.is_null() && subject != "" && !value.is_null()) {
            tell(rule, subject, std::move(value));
        }
    }
}

http2::Response ToldParameters::serve(const http2::Request& request,
                                      const std::string& route,
                                      const http2::Handler& handler) const {
    std::vector<const ToldParameter*> mine;
    for (const auto& rule : rules_) {
        if (rule.method == request.method && rule.route == route) {
            mine.push_back(&rule);
        }
    }
    if (mine.empty()) {
        return handler(request);
    }
    const auto request_body = body_of(request.headers, request.body);
    json response_body;
    const auto tell = [&](bool first) {
        bool told = false;
        for (const auto* rule : mine) {
            if (rule->first != first) {
                continue;
            }
            const auto subject =
                is_source(rule->subject)
                    ? parameter_of(rule->subject, request, request_body, response_body)
                    : json(rule->subject);
            auto value = parameter_of(rule->parameter, request, request_body, response_body);
            if (subject.is_null() || subject == "" || value.is_null()) {
                continue; // an optional parameter that is absent says nothing
            }
            this->tell(*rule, subject, std::move(value));
            told = true;
        }
        return told;
    };
    if (tell(true) && !facts_->taken(kAtMost)) {
        spdlog::warn(
            "told_parameters: the CHF does not know yet what {} {} said", request.method, route);
    }
    auto response = handler(request);
    if (response.status >= 200 && response.status < 300) {
        response_body = body_of(response.headers, response.body);
        tell(false);
    }
    return response;
}

} // namespace sbi_core
