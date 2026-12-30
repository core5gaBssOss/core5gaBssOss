#include "strange_use.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <set>
#include <stdexcept>
#include <thread>

namespace chf {

using nlohmann::json;

namespace {

constexpr std::chrono::seconds kLongest = std::chrono::hours(24 * 30); // as the facts are kept

} // namespace

tl::expected<StrangeUseSettings, std::string> parse_strange_use(const json& setting) {
    static const std::set<std::string> kKnown{
        "enabled", "hold_seconds", "quiet_seconds", "smsc_base_url", "answer_yes", "answer_no"};
    StrangeUseSettings out;
    if (!setting.is_object()) {
        return tl::unexpected("must be an object");
    }
    for (const auto& [name, value] : setting.items()) {
        if (!kKnown.contains(name)) {
            return tl::unexpected("unknown setting " + name);
        }
    }
    try {
        out.enabled = setting.value("enabled", false);
        out.hold = std::chrono::seconds(setting.value("hold_seconds", out.hold.count()));
        out.quiet = std::chrono::seconds(setting.value("quiet_seconds", out.quiet.count()));
        out.smsc_base_url = setting.value("smsc_base_url", "");
        out.answer_yes = setting.value("answer_yes", out.answer_yes);
        out.answer_no = setting.value("answer_no", out.answer_no);
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    if (out.hold < std::chrono::seconds(1) || out.quiet < out.hold || out.quiet > kLongest) {
        return tl::unexpected("hold_seconds from 1, and quiet_seconds from that to 30 days");
    }
    if (out.answer_yes.empty() || out.answer_no.empty() ||
        out.answer_yes.starts_with(out.answer_no) || out.answer_no.starts_with(out.answer_yes)) {
        return tl::unexpected("answer_yes and answer_no must begin differently");
    }
    if (out.enabled && !out.smsc_base_url.starts_with("https://")) {
        return tl::unexpected("smsc_base_url is needed");
    }
    return out;
}

std::string StrangeUse::key(const std::string& supi, const char* what) {
    return "chf:strange:" + redis_.tag(supi) + ":" + what;
}

void StrangeUse::seen(const std::string& supi) {
    if (!redis_.with([&](auto& r) {
            return r.set(key(supi, "state"),
                         "asked",
                         std::chrono::duration_cast<std::chrono::milliseconds>(settings_.quiet),
                         sw::redis::UpdateType::NOT_EXIST);
        })) {
        return;
    }
    redis_.with([&](auto& r) { return r.del(key(supi, "told")); });
    facts_.set(supi, kFact, true, unix_ms() + settings_.hold.count() * 1000);
    spdlog::info("chf: the use of {} looks strange; what the customer bought against it holds for "
                 "{} s",
                 supi,
                 settings_.hold.count());
}

void StrangeUse::refused(const std::string& supi, const std::string& message) {
    if (!redis_.with([&](auto& r) {
            return r.set(key(supi, "told"),
                         "1",
                         std::chrono::duration_cast<std::chrono::milliseconds>(kLongest),
                         sw::redis::UpdateType::NOT_EXIST);
        })) {
        return;
    }
    if (!messages_.try_post([this, supi, message] {
            for (int attempt = 1; !send_(supi, message); ++attempt) {
                if (attempt == 5) {
                    spdlog::error("chf: {} is not told that the use is stopped", supi);
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(200 * attempt));
            }
        })) {
        spdlog::error("chf: too many messages wait, {} is not told that the use is stopped", supi);
    }
}

StrangeUse::Answer StrangeUse::answer(const std::string& supi, const std::string& text) {
    if (!redis_.with([&](auto& r) { return r.get(key(supi, "state")); })) {
        return Answer::NotAsked;
    }
    const auto begin =
        std::ranges::find_if_not(text, [](unsigned char c) { return std::isspace(c) != 0; });
    const std::string said(begin, text.end());
    const auto keep = [&](const char* state, std::chrono::seconds time) {
        redis_.with([&](auto& r) {
            return r.set(key(supi, "state"),
                         state,
                         std::chrono::duration_cast<std::chrono::milliseconds>(time));
        });
    };
    if (said.starts_with(settings_.answer_yes)) {
        keep("mine", settings_.quiet);
        facts_.set(supi, kFact, false);
        spdlog::info("chf: {} says the use is their own, it goes on", supi);
        return Answer::Resumed;
    }
    if (said.starts_with(settings_.answer_no)) {
        keep("not-mine", kLongest);
        facts_.set(supi, kFact, true);
        spdlog::info("chf: {} says the use is not their own, it stays stopped", supi);
        return Answer::Stopped;
    }
    return Answer::NotUnderstood;
}

StrangeUse::Send send_by_smsc(std::string smsc_base_url,
                              const std::string& nrf_base,
                              const std::string& nf_instance_id,
                              const sbi_core::http2::TlsConfig& tls) {
    struct Way {
        Way(const sbi_core::http2::TlsConfig& tls, const std::string& nrf, const std::string& id)
            : client(tls), oauth(client, nrf + "/oauth2/token", id, "smsc-admin", "SMS_IWMSC") {}
        sbi_core::http2::Client client;
        sbi_core::OAuth2Client oauth;
    };
    auto way = std::make_shared<Way>(tls, nrf_base, nf_instance_id);
    way->client.set_timeouts(std::chrono::seconds(3), std::chrono::seconds(3));
    return
        [way, base = std::move(smsc_base_url)](const std::string& supi, const std::string& text) {
            const auto token = way->oauth.get_bearer_token();
            if (!token.has_value()) {
                spdlog::warn("chf: no token for the SMSC: {}", token.error());
                return false;
            }
            sbi_core::http2::ClientRequest req;
            req.method = "POST";
            req.url = base + "/smsc-admin/v1/messages";
            req.headers.emplace("content-type", "application/json");
            req.headers.emplace("authorization", "Bearer " + *token);
            req.body = json{{"supi", supi}, {"text", text}}.dump();
            const auto resp = way->client.send(req);
            if (resp.has_value() && resp->status == 202) {
                return true;
            }
            spdlog::warn("chf: the SMSC does not take a message: {}",
                         resp.has_value() ? std::to_string(resp->status) + " " + resp->body
                                          : resp.error());
            return false;
        };
}

} // namespace chf
