#include "keys.hpp"

#include <spdlog/spdlog.h>

#include <cstdint>
#include <fstream>
#include <utility>
#include <vector>

#include "aka_crypto/hex.hpp"

namespace seal {

using nlohmann::json;

namespace {

// Where a key is stored. The encryption binds it to this name.
std::string name_of(const std::string& service, const json& target) {
    return json::array({service, target}).dump();
}

} // namespace

Keys::Keys(nf_config::StateMap& state, Settings settings, const aka_crypto::Aes256Key& kek)
    : settings_(std::move(settings)), kek_(kek), state_(state) {
    for (auto& [name, sealed] : state_.load()) {
        sealed_.emplace(name, std::move(sealed));
    }
}

std::optional<Refusal> Keys::check(const ValServices& services,
                                   const std::string& caller,
                                   const std::string& service,
                                   const json& target) {
    if (!services_of(services, caller).contains(service)) {
        return Refusal{
            .status = 403, .why = "the caller does not act for this service", .where = ""};
    }
    if (!target.is_null() && find_service(services, service)->find(target) == nullptr) {
        return Refusal{.status = 404, .why = "no such user of the service", .where = ""};
    }
    return std::nullopt;
}

tl::expected<json, Refusal>
Keys::put(const ValServices& services, const std::string& caller, const json& request) {
    const auto service = request.at("valServiceId").get<std::string>();
    const auto target = request.value("valTgtUe", json());
    if (auto wrong = check(services, caller, service, target)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto payload = request.value("payload", std::string{});
    if (payload.empty() || payload.size() > settings_.largest) {
        return tl::make_unexpected(
            Refusal{.status = 400, .why = "no key parameters, or too many", .where = "/payload"});
    }
    const auto name = name_of(service, target);
    const auto plain = json{{"key", payload}, {"client", request.at("skmcUri")}}.dump();
    const auto sealed = aka_crypto::aes256gcm_seal(
        kek_, std::vector<std::uint8_t>(plain.begin(), plain.end()), name);
    if (!sealed.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "the key cannot be encrypted", .where = ""});
    }
    {
        const std::lock_guard lock(mutex_);
        if (!sealed_.contains(name) && sealed_.size() >= settings_.most) {
            forget_others(services);
        }
        if (!sealed_.contains(name) && sealed_.size() >= settings_.most) {
            return tl::make_unexpected(
                Refusal{.status = 500, .why = "too many keys at the server", .where = ""});
        }
        auto text = aka_crypto::to_hex(*sealed);
        state_.put(name, text);
        sealed_[name] = std::move(text);
    }
    spdlog::info("seal: a server set the key parameters of the service {}", service);
    json answer{{"skmcUri", request.at("skmcUri")},
                {"valServiceId", service},
                {"skmsId", settings_.server_id}};
    for (const char* same : {"valTgtUe", "payloadId"}) {
        if (request.contains(same)) {
            answer[same] = request.at(same);
        }
    }
    if (request.contains("suppFeat")) {
        answer["suppFeat"] = "0";
    }
    return answer;
}

tl::expected<json, Refusal> Keys::get(const ValServices& services,
                                      const std::string& caller,
                                      const std::string& service,
                                      const json& target) const {
    if (auto wrong = check(services, caller, service, target)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto name = name_of(service, target);
    std::string text;
    {
        const std::lock_guard lock(mutex_);
        const auto it = sealed_.find(name);
        if (it == sealed_.end()) {
            return tl::make_unexpected(
                Refusal{.status = 404, .why = "no key parameters are set", .where = ""});
        }
        text = it->second;
    }
    const auto sealed = aka_crypto::from_hex(text);
    const auto plain =
        sealed.has_value() ? aka_crypto::aes256gcm_open(kek_, *sealed, name) : std::nullopt;
    if (!plain.has_value()) {
        spdlog::error("seal: a stored key does not open: another key file, or it was changed");
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "the stored key cannot be read", .where = ""});
    }
    const auto kept = json::parse(*plain);
    json out{{"userUri", kept.at("client")},
             {"skmsId", settings_.server_id},
             {"valService", service},
             {"keyInfo", kept.at("key")}};
    if (!target.is_null()) {
        out["valTgtUe"] = target;
    }
    return out;
}

void Keys::forget_others(const ValServices& services) {
    std::erase_if(sealed_, [&](const auto& one) {
        const auto name = json::parse(one.first);
        const auto* service = find_service(services, name.at(0).template get<std::string>());
        if (service != nullptr && (name.at(1).is_null() || service->find(name.at(1)) != nullptr)) {
            return false;
        }
        state_.remove(one.first);
        return true;
    });
}

std::optional<aka_crypto::Aes256Key> read_kek(const std::string& path) {
    std::ifstream in(path);
    std::string text;
    in >> text;
    return aka_crypto::from_hex<32>(text);
}

} // namespace seal
