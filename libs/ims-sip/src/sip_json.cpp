#include "ims_sip/sip_json.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <resip/stack/HeaderTypes.hxx>
#include <resip/stack/MethodTypes.hxx>
#include <rutil/DataStream.hxx>
#include <sstream>
#include <string_view>
#include <vector>

namespace ims_sip {

using nlohmann::json;

namespace {

constexpr std::string_view kResponse = "-response";

// Header fields that TS 24.229 V19.7.0 uses and the SIP stack has no name for.
constexpr std::array<std::string_view, 28> kMore{
    "Additional-Identity",
    "Attestation-Info",
    "Cellular-Network-Info",
    "DC-Info",
    "Feature-Caps",
    "Geolocation",
    "Geolocation-Routing",
    "Handover-Info",
    "Info-Package",
    "Origination-Id",
    "P-Asserted-Service",
    "P-Early-Media",
    "P-Preferred-Service",
    "P-Private-Network-Indication",
    "P-Profile-Key",
    "P-Served-User",
    "P-User-Database",
    "Priority-Share",
    "Priority-Verstat",
    "Recv-Info",
    "Relayed-Charge",
    "Resource-Priority",
    "Resource-Share",
    "Response-Source",
    "Restoration-Info",
    "Service-Interact-Info",
    "Session-ID",
    "User-to-User",
};

constexpr std::array<std::string_view, 9> kSecret{"Authorization",
                                                  "Proxy-Authorization",
                                                  "WWW-Authenticate",
                                                  "Proxy-Authenticate",
                                                  "Authentication-Info",
                                                  "Security-Client",
                                                  "Security-Server",
                                                  "Security-Verify",
                                                  "Cookie"};

// Free text, where a comma or a semicolon separates nothing.
constexpr std::array<std::string_view, 6> kText{
    "Date", "Organization", "Server", "Subject", "User-Agent", "Warning"};

// RFC 8866 5.14.
constexpr std::array<std::string_view, 6> kMedia{
    "audio", "video", "text", "application", "message", "image"};
constexpr std::array<std::string_view, 3> kOfMedia{"port", "codec", "bandwidth"};

std::string lower(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return std::tolower(c); });
    return out;
}

bool one_of(const auto& names, std::string_view name) {
    return std::ranges::any_of(names, [&](auto known) { return lower(known) == lower(name); });
}

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos
               ? std::string_view{}
               : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

// The name as the RFCs write it, or empty for one that cannot be used.
std::string header_name(std::string_view name) {
    if (one_of(kSecret, name)) {
        return {};
    }
    const auto type = resip::Headers::getType(name.data(), name.size());
    if (type != resip::Headers::UNKNOWN) {
        return resip::Headers::getHeaderName(type).c_str();
    }
    const auto more =
        std::ranges::find_if(kMore, [&](auto known) { return lower(known) == lower(name); });
    return more == kMore.end() ? std::string{} : std::string(*more);
}

// Up to the first of `ends` outside quotes and angle brackets.
std::string_view up_to(std::string_view text, std::string_view ends) {
    bool quoted = false;
    bool angle = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                quoted = false;
            }
        } else if (c == '"') {
            quoted = true;
        } else if (c == '<' || c == '>') {
            angle = c == '<';
        } else if (!angle && ends.contains(c)) {
            return text.substr(0, i);
        }
    }
    return text;
}

json header_json(const std::string& name, std::string_view text) {
    text = trim(text);
    if (one_of(kText, name)) {
        return {{"value", text}};
    }
    text = up_to(text, ",");
    const auto value = up_to(text, ";");
    json out{{"value", trim(value)}};
    text.remove_prefix(value.size());
    while (!text.empty()) {
        text.remove_prefix(1); // the semicolon
        const auto parameter = up_to(text, ";");
        text.remove_prefix(parameter.size());
        const auto key = up_to(parameter, "=");
        auto content = trim(parameter.substr(key.size()));
        const auto parameter_name = lower(trim(key));
        if (parameter_name.empty() || out.contains(parameter_name)) {
            continue;
        }
        if (content.empty()) {
            out[parameter_name] = true;
            continue;
        }
        content = trim(content.substr(1));
        if (content.size() >= 2 && content.front() == '"' && content.back() == '"') {
            content = content.substr(1, content.size() - 2);
        }
        out[parameter_name] = content;
    }
    return out;
}

std::optional<int> number(std::string_view text) {
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end != text.data() ? std::optional(value) : std::nullopt;
}

json sdp_json(std::string_view body) {
    json out = json::object();
    json* media = nullptr;
    std::string format; // the first of the media line
    while (!body.empty()) {
        const auto line = trim(body.substr(0, body.find('\n')));
        body.remove_prefix(std::min(
            body.size(),
            body.find('\n') == std::string_view::npos ? body.size() : body.find('\n') + 1));
        if (line.starts_with("m=")) {
            std::istringstream words{std::string(line.substr(2))};
            std::string kind;
            std::string port;
            std::string transport;
            format.clear();
            words >> kind >> port >> transport >> format;
            media = one_of(kMedia, kind) && !out.contains(kind) ? &out[kind] : nullptr;
            if (media != nullptr) {
                *media = json::object();
                if (const auto n = number(port)) {
                    (*media)["port"] = *n;
                }
                // Without an rtpmap: a static payload type, or a format that has a name.
                (*media)["codec"] = format;
            }
        } else if (media != nullptr && line.starts_with("b=AS:")) {
            if (const auto n = number(line.substr(5))) {
                (*media)["bandwidth"] = *n;
            }
        } else if (media != nullptr && line.starts_with("a=rtpmap:" + format + " ")) {
            const auto codec = trim(line.substr(format.size() + 10));
            (*media)["codec"] = codec.substr(0, codec.find('/'));
        }
    }
    return out;
}

} // namespace

std::string message_name(const resip::SipMessage& message) {
    const auto& name = resip::getMethodName(message.method());
    return std::string(name.data(), name.size()) +
           (message.isResponse() ? std::string(kResponse) : "");
}

json message_json(const resip::SipMessage& message) {
    resip::Data encoded;
    {
        resip::DataStream stream(encoded);
        message.encode(stream);
    }
    std::string_view text(encoded.data(), encoded.size());
    const auto next_line = [&] {
        const auto end = text.find("\r\n");
        const auto line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 2);
        return line;
    };
    json out;
    const auto start = next_line();
    if (message.isResponse()) {
        out["status"] = message.header(resip::h_StatusLine).responseCode();
    } else {
        const auto uri = start.substr(std::min(start.size(), start.find(' ') + 1));
        out["requestUri"] = uri.substr(0, uri.find(' '));
    }
    const auto& method = resip::getMethodName(message.method());
    out["method"] = std::string_view(method.data(), method.size());
    std::string type;
    for (auto line = next_line(); !line.empty(); line = next_line()) {
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        const auto name = header_name(trim(line.substr(0, colon)));
        if (name.empty() || out.contains(name)) {
            continue;
        }
        out[name] = header_json(name, line.substr(colon + 1));
        if (name == "Content-Type") {
            type = lower(out[name].at("value").get<std::string>());
        }
    }
    if (type == "application/sdp") {
        out["sdp"] = sdp_json(text);
    }
    return out;
}

std::optional<std::string> unknown_parameter(const std::string& message,
                                             const std::string& json_pointer) {
    const bool response = message.ends_with(kResponse);
    const auto method = message.substr(0, message.size() - (response ? kResponse.size() : 0));
    const auto type = resip::getMethodType(resip::Data(method));
    if (type == resip::UNKNOWN || (type == resip::ACK && response)) {
        return "SIP has no message " + message;
    }
    std::vector<std::string> names;
    for (json::json_pointer rest(json_pointer); !rest.empty(); rest.pop_back()) {
        names.insert(names.begin(), rest.back());
    }
    const auto& first = names.front();
    if (first == "sdp") {
        return names.size() == 3 && std::ranges::find(kMedia, names[1]) != kMedia.end() &&
                       std::ranges::find(kOfMedia, names[2]) != kOfMedia.end()
                   ? std::nullopt
                   : std::optional<std::string>("SDP has sdp/<kind of media>/port, codec or "
                                                "bandwidth");
    }
    if (first == "method" || first == (response ? "status" : "requestUri")) {
        return names.size() == 1 ? std::nullopt
                                 : std::optional<std::string>(first + " has no members");
    }
    if (one_of(kSecret, first)) {
        return first + " is kept secret";
    }
    if (header_name(first) != first) {
        return message + " has no " + first;
    }
    return names.size() == 2 ? std::nullopt
                             : std::optional<std::string>(first + " needs /value or the name of a "
                                                                  "parameter");
}

json parameters() {
    json fields = json::object();
    const auto add = [&](std::string_view name) {
        if (!name.empty() && !one_of(kSecret, name)) {
            fields[std::string(name)] = "header field";
        }
    };
    for (int type = 0; type < resip::Headers::MAX_HEADERS; ++type) {
        const auto& name = resip::Headers::getHeaderName(static_cast<resip::Headers::Type>(type));
        if (!name.empty() && name != "RESIP_DO_NOT_USE") { // a place in its table, no field
            add({name.data(), name.size()});
        }
    }
    std::ranges::for_each(kMore, add);
    fields["method"] = nullptr;
    json types{{"header field", {{"value", nullptr}}}, {"sdp", json::object()}};
    for (const auto part : kOfMedia) {
        types["media"][std::string(part)] = nullptr;
    }
    for (const auto kind : kMedia) {
        types["sdp"][std::string(kind)] = "media";
    }
    fields["sdp"] = "sdp";
    types["response"] = types["request"] = fields;
    types["request"]["requestUri"] = nullptr;
    types["response"]["status"] = nullptr;
    json messages = json::object();
    for (int type = 0; type < resip::MAX_METHODS; ++type) {
        const auto method = static_cast<resip::MethodTypes>(type);
        const auto& name = resip::getMethodName(method);
        if (method == resip::UNKNOWN || method == resip::RESPONSE || name.empty()) {
            continue;
        }
        const std::string text(name.data(), name.size());
        messages[text] = "request";
        if (method != resip::ACK) {
            messages[text + std::string(kResponse)] = "response";
        }
    }
    return {{"messages", messages}, {"types", types}};
}

} // namespace ims_sip
