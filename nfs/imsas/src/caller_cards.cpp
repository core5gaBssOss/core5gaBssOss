#include "caller_cards.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <resip/stack/GenericUri.hxx>
#include <utility>

#include "TS29175_Nimsas_ImsParameterProvision.hpp"
#include "aka_crypto/eap_aka_prime.hpp"
#include "ims_sip/identity.hpp"

namespace imsas {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;
using http2::problem_response;

constexpr const char* kData = "/nimsas-ipp/v1/{imsUeId}/ims-pp-data-store/{afInstanceId}";
// Own choice: the standards name no service indication for it.
constexpr const char* kIndication = "/repository-data/RCD";
// A SIP request with more than this in one header does not get through every network.
constexpr std::size_t kMostOctets = 4096;
constexpr const char* kPrefix = "impu-";

std::string base64(const std::string& text) {
    return aka_crypto::eap::base64_encode({text.begin(), text.end()});
}

// RFC 9796 5: the phone must be able to check where a card or picture comes from. Nothing in it can
// end the header field.
bool is_https(const std::string& uri) {
    return uri.size() < 2048 && uri.starts_with("https://") && uri.size() > 8 &&
           std::ranges::all_of(uri, [](unsigned char c) {
               return c > 0x20 && c < 0x7f &&
                      std::string_view("<>\"\\^`{|}").find(static_cast<char>(c)) ==
                          std::string_view::npos;
           });
}

struct Property {
    const char* group; // of RcdInformation
    const char* name;  // there
    const char* vcard; // RFC 6350
    const char* type;  // RFC 7095
};
constexpr std::array kProperties{
    Property{"identifProps", "fns", "fn", "text"},
    Property{"identifProps", "nProp", "n", "text"},
    Property{"identifProps", "nickNames", "nickname", "text"},
    Property{"identifProps", "photos", "photo", "uri"},
    Property{"delvAddrProps", "adrs", "adr", "text"},
    Property{"commsProps", "tels", "tel", "text"},
    Property{"commsProps", "emails", "email", "text"},
    Property{"commsProps", "langs", "lang", "language-tag"},
    Property{"geogrProps", "tzs", "tz", "text"},
    Property{"geogrProps", "geos", "geo", "uri"},
    Property{"organProps", "titles", "title", "text"},
    Property{"organProps", "roles", "role", "text"},
    Property{"organProps", "logos", "logo", "uri"},
    Property{"organProps", "orgs", "org", "text"},
    Property{"explanProps", "categories", "categories", "text"},
    Property{"explanProps", "notes", "note", "text"},
    Property{"explanProps", "sounds", "sound", "uri"},
    Property{"explanProps", "uid", "uid", "uri"},
    Property{"explanProps", "urls", "url", "uri"},
};

tl::expected<json, std::string> jcard_of(const json& information) {
    auto properties = json::array({json::array({"version", json::object(), "text", "4.0"})});
    if (information.value("explanProps", json::object()).value("version", "4.0") != "4.0") {
        return tl::unexpected(std::string("the version of a jCard is 4.0"));
    }
    for (const auto& property : kProperties) {
        const auto group = information.value(property.group, json::object());
        const auto it = group.find(property.name);
        if (it == group.end()) {
            continue;
        }
        for (const auto& value : it->is_array() ? *it : json::array({*it})) {
            const auto text = value.get<std::string>();
            // A picture, a sound and a link are loaded by the phone.
            const bool loaded = std::string_view(property.type) == "uri" &&
                                std::string_view(property.vcard) != "geo" &&
                                std::string_view(property.vcard) != "uid";
            if (text.empty() || (loaded && !is_https(text))) {
                return tl::unexpected(std::string(property.name) +
                                      (text.empty() ? " is empty" : " is not an https address"));
            }
            properties.push_back({property.vcard, json::object(), property.type, text});
        }
    }
    return json::array({"vcard", std::move(properties)});
}

http2::Response hss_silent() {
    return problem_response(
        500, "Internal Server Error", "the HSS does not answer", "SYSTEM_FAILURE");
}

http2::Response unknown_user() {
    return problem_response(
        404, "Not Found", "the HSS does not know this public identity", "USER_NOT_FOUND");
}

bool starts_call_or_message(const resip::SipMessage& m) {
    return (m.method() == resip::INVITE || m.method() == resip::MESSAGE) &&
           !m.header(resip::h_To).exists(resip::p_tag);
}

// RFC 3323: a caller who hides the name shows no card either.
bool is_private(const resip::SipMessage& m) {
    if (!m.exists(resip::h_Privacies)) {
        return false;
    }
    for (const auto& field : m.header(resip::h_Privacies)) {
        for (const auto& value : field.value()) {
            if (!isEqualNoCase(value, "none")) {
                return true;
            }
        }
    }
    return false;
}

bool is_card(const resip::GenericUri& info) {
    return info.exists(resip::p_purpose) && (isEqualNoCase(info.param(resip::p_purpose), "jcard") ||
                                             isEqualNoCase(info.param(resip::p_purpose), "icon"));
}

} // namespace

tl::expected<std::string, std::string> call_info_of(const json& entry) {
    const auto data = entry.value("rcdProp", json::object());
    if (data.contains("rcdSrvAddr")) {
        return tl::unexpected(std::string("a server for cards cannot be asked: give the card "
                                          "itself or its address"));
    }
    if (data.contains("rcdUrl") == data.contains("rcdInfo")) { // TS 23.228 AF.2.2.1
        return tl::unexpected(std::string("one of rcdUrl and rcdInfo is needed"));
    }
    std::string uri;
    if (data.contains("rcdUrl")) {
        uri = data.at("rcdUrl").get<std::string>();
        if (!is_https(uri)) {
            return tl::unexpected(std::string("rcdUrl is not an https address"));
        }
    } else {
        const auto card = jcard_of(data.at("rcdInfo"));
        if (!card) {
            return tl::unexpected(card.error());
        }
        uri = "data:application/json;base64," + base64(card->dump());
        if (uri.size() > kMostOctets) {
            return tl::unexpected(std::string("the card is too long for a call"));
        }
    }
    return "<" + uri + ">;purpose=jcard;rcd-np";
}

CallerCards::CallerCards(Settings settings,
                         Send send,
                         Later later,
                         std::function<Clock::time_point()> now)
    : settings_(std::move(settings)), send_(std::move(send)), later_(std::move(later)),
      now_(std::move(now)) {}

tl::expected<CallerCards::Stored, http2::Response>
CallerCards::stored(const std::string& ims_ue_id) {
    const auto resp = send_("GET",
                            settings_.hss_base + "/nhss-ims-sdm/v1/" +
                                sbi_core::uri::encode_path_segment(ims_ue_id) + kIndication,
                            "");
    const auto body = resp ? json::parse(resp->body, nullptr, false) : json();
    if (resp && resp->status == 404) {
        if (body.is_object() && body.value("cause", "") == "DATA_NOT_FOUND") {
            return Stored{};
        }
        return tl::unexpected(unknown_user());
    }
    if (!resp || resp->status != 200 || !body.is_object()) {
        return tl::unexpected(hss_silent());
    }
    try {
        const auto text =
            aka_crypto::eap::base64_decode(body.at("serviceData").get<std::string>()).value();
        return Stored{.sequence = body.at("sequenceNumber").get<std::int64_t>(),
                      .entries = json::parse(text.begin(), text.end()).at("entries")};
    } catch (const std::exception& e) {
        spdlog::warn("imsas: the card of a user at the HSS cannot be read: {}", e.what());
        return tl::unexpected(hss_silent());
    }
}

void CallerCards::know(const std::string& ims_ue_id, const json& entries) {
    std::string call_info;
    if (!entries.empty()) {
        call_info = call_info_of(entries.back().at("data")).value_or("");
    }
    const auto impu =
        ims_ue_id.starts_with(kPrefix) ? ims_ue_id.substr(std::string(kPrefix).size()) : ims_ue_id;
    const std::scoped_lock lock(mutex_);
    if (known_.size() >= settings_.most && !known_.contains(impu)) {
        std::erase_if(
            known_, [&](const auto& one) { return now_() - one.second.read > settings_.refresh; });
        if (known_.size() >= settings_.most) {
            return;
        }
    }
    known_[impu] = {.call_info = std::move(call_info), .read = now_()};
}

std::optional<http2::Response>
CallerCards::change(const std::string& ims_ue_id,
                    const std::function<bool(json& entries)>& change) {
    for (int attempt = 0; attempt < 5; ++attempt) {
        auto now = stored(ims_ue_id);
        if (!now) {
            return now.error();
        }
        if (!change(now->entries)) {
            return std::nullopt;
        }
        // TS 29.562 5.3.2.7: one higher, and 1 after 65535.
        const auto next = now->sequence >= 65535 ? 1 : now->sequence + 1;
        const json body{{"sequenceNumber", next},
                        {"serviceData", base64(json{{"entries", now->entries}}.dump())}};
        const auto resp = send_("PUT",
                                settings_.hss_base + "/nhss-ims-sdm/v1/" +
                                    sbi_core::uri::encode_path_segment(ims_ue_id) + kIndication,
                                body.dump());
        if (resp && (resp->status == 200 || resp->status == 201 || resp->status == 204)) {
            know(ims_ue_id, now->entries);
            return std::nullopt;
        }
        if (!resp || resp->status != 409) { // 409: somebody else was faster
            return hss_silent();
        }
    }
    return hss_silent();
}

http2::Response
CallerCards::put(const std::string& ims_ue_id, const std::string& af, const json& entry) {
    if (const auto card = call_info_of(entry); !card) {
        return problem_response(400, "Bad Request", card.error(), "OPTIONAL_IE_INCORRECT");
    }
    bool is_new = true;
    const auto refused = change(ims_ue_id, [&](json& entries) {
        auto others = json::array();
        for (const auto& one : entries) {
            if (one.at("afInstanceId") != af) {
                others.push_back(one);
            }
        }
        is_new = others.size() == entries.size();
        others.push_back({{"afInstanceId", af}, {"data", entry}});
        entries = std::move(others);
        return true;
    });
    if (refused) {
        return *refused;
    }
    auto out = http2::Response::json(is_new ? 201 : 200, entry.dump());
    if (is_new) {
        out.headers.emplace("location",
                            settings_.self_base + "/nimsas-ipp/v1/" +
                                sbi_core::uri::encode_path_segment(ims_ue_id) +
                                "/ims-pp-data-store/" + sbi_core::uri::encode_path_segment(af));
    }
    return out;
}

http2::Response CallerCards::remove(const std::string& ims_ue_id, const std::string& af) {
    bool there = false;
    const auto refused = change(ims_ue_id, [&](json& entries) {
        auto others = json::array();
        for (const auto& one : entries) {
            if (one.at("afInstanceId") != af) {
                others.push_back(one);
            }
        }
        there = others.size() != entries.size();
        entries = std::move(others);
        return there;
    });
    if (refused) {
        return *refused;
    }
    if (!there) {
        return problem_response(404,
                                "Not Found",
                                "this application function gave no card for the user",
                                "DATA_NOT_FOUND");
    }
    http2::Response out;
    out.status = 204;
    return out;
}

void CallerCards::read(const std::string& impu) {
    if (const auto now = stored(kPrefix + impu)) {
        know(impu, now->entries);
    }
}

void CallerCards::apply(resip::SipMessage& request) {
    if (!starts_call_or_message(request)) {
        return;
    }
    const auto served = ims_sip::served_user(request);
    if (!served || !served->originating || served->user.empty()) {
        return;
    }
    const bool hidden = is_private(request);
    bool has_one = false;
    if (request.exists(resip::h_CallInfos)) {
        auto& infos = request.header(resip::h_CallInfos);
        for (auto it = infos.begin(); it != infos.end();) {
            if (!is_card(*it)) {
                ++it;
            } else if (settings_.keep_callers && !hidden) {
                has_one = true;
                ++it;
            } else {
                it = infos.erase(it);
            }
        }
        if (infos.empty()) {
            request.remove(resip::h_CallInfos);
        }
    }
    if (hidden || has_one) {
        return;
    }
    std::string card;
    bool old = true;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = known_.find(served->user); it != known_.end()) {
            card = it->second.call_info;
            old = now_() - it->second.read > settings_.refresh;
            if (old) {
                it->second.read = now_(); // one reading, not one for each call
            }
        }
    }
    if (old) {
        later_([this, user = served->user] { read(user); });
    }
    if (!card.empty()) {
        const resip::HeaderFieldValue value(card.data(), static_cast<unsigned int>(card.size()));
        const resip::GenericUri parsed(value, resip::Headers::CallInfo);
        request.header(resip::h_CallInfos).push_back(parsed);
    }
}

void add_card_routes(http2::Server& server, CallerCards& cards) {
    server.add_route("PUT", kData, [&cards](const http2::Request& req) {
        http2::Response err;
        const auto body = http2::parse_json_body<sbi_gen::ImsPpDataEntry>(req, err);
        return body ? cards.put(req.path_params.at("imsUeId"),
                                req.path_params.at("afInstanceId"),
                                json(*body))
                    : err;
    });
    server.add_route("DELETE", kData, [&cards](const http2::Request& req) {
        return cards.remove(req.path_params.at("imsUeId"), req.path_params.at("afInstanceId"));
    });
}

} // namespace imsas
