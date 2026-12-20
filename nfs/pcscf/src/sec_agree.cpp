#include "sec_agree.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <resip/stack/ExtensionParameter.hxx>
#include <string_view>

namespace pcscf {
namespace {

constexpr std::string_view kIpsec = "ipsec-3gpp";

std::string_view trimmed(std::string_view text) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && blank(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && blank(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

std::string lower(std::string_view text) {
    std::string out(trimmed(text));
    std::ranges::transform(
        out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

template <typename Number>
std::optional<Number> number(const Mechanism& mechanism, const std::string& name) {
    const auto found = mechanism.parameters.find(name);
    if (found == mechanism.parameters.end()) {
        return std::nullopt;
    }
    const auto& text = found->second;
    Number value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::string value_or(const Mechanism& mechanism, const std::string& name, const char* otherwise) {
    const auto found = mechanism.parameters.find(name);
    return found == mechanism.parameters.end() ? otherwise : found->second;
}

std::optional<SaEnd> sa_end(const Mechanism& mechanism) {
    const auto spi_c = number<std::uint32_t>(mechanism, "spi-c");
    const auto spi_s = number<std::uint32_t>(mechanism, "spi-s");
    const auto port_c = number<std::uint16_t>(mechanism, "port-c");
    const auto port_s = number<std::uint16_t>(mechanism, "port-s");
    if (!spi_c || !spi_s || !port_c || !port_s) {
        return std::nullopt;
    }
    // RFC 4303 2.1 reserves SPIs 0 to 255; TS 33.203 7.1 excludes the standard SIP ports.
    const auto usable = [](std::uint16_t port) {
        return port != 0 && port != 5060 && port != 5061;
    };
    if (*spi_c < 256 || *spi_s < 256 || *spi_c == *spi_s || !usable(*port_c) || !usable(*port_s) ||
        *port_c == *port_s) {
        return std::nullopt;
    }
    return SaEnd{
        .spi_client = *spi_c, .spi_server = *spi_s, .port_client = *port_c, .port_server = *port_s};
}

} // namespace

Mechanisms parse_mechanisms(const resip::ParserContainer<resip::Token>& header) {
    Mechanisms out;
    for (const auto& token : header) {
        const resip::Data encoded = resip::Data::from(token);
        std::string_view rest(encoded.data(), encoded.size());
        Mechanism mechanism;
        for (bool first = true; first || !rest.empty(); first = false) {
            const auto end = rest.find(';');
            const auto part = rest.substr(0, end);
            rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
            if (first) {
                mechanism.name = lower(part);
                continue;
            }
            const auto equal = part.find('=');
            mechanism.parameters[lower(part.substr(0, equal))] =
                equal == std::string_view::npos ? "" : lower(part.substr(equal + 1));
        }
        if (!mechanism.parameters.contains("mediasec")) {
            out.push_back(std::move(mechanism));
        }
    }
    return out;
}

resip::Token to_token(const Mechanism& mechanism) {
    resip::Token token{resip::Data(mechanism.name)};
    for (const auto& [name, value] : mechanism.parameters) {
        if (name == "q") {
            token.param(resip::p_q) = resip::QValue(resip::Data(value));
        } else {
            token.param(resip::ExtensionParameter(name.c_str())) = resip::Data(value);
        }
    }
    return token;
}

bool supported(const Algorithms& a) {
    static const std::array<std::string_view, 2> kHmacs{"hmac-sha-1-96", "hmac-sha2-256-128"};
    const bool hmac = std::ranges::find(kHmacs, a.integrity) != kHmacs.end();
    if (a.encryption == "null") {
        return hmac || a.integrity == "aes-gmac" || a.integrity == "aes-gmac-us";
    }
    if (a.encryption == "aes-cbc") {
        return hmac;
    }
    return (a.encryption == "aes-gcm" || a.encryption == "aes-gcm-us") && a.integrity == "null";
}

std::optional<Agreement> agree(const std::vector<Algorithms>& own, const Mechanisms& offered) {
    for (const auto& algorithms : own) {
        for (const auto& mechanism : offered) {
            if (mechanism.name != kIpsec || value_or(mechanism, "prot", "esp") != "esp" ||
                value_or(mechanism, "mod", "trans") != "trans" ||
                value_or(mechanism, "alg", "") != algorithms.integrity ||
                value_or(mechanism, "ealg", "null") != algorithms.encryption) {
                continue;
            }
            if (const auto ue = sa_end(mechanism)) {
                return Agreement{.algorithms = algorithms, .ue = *ue};
            }
        }
    }
    return std::nullopt;
}

Mechanisms server_list(const std::vector<Algorithms>& own, const SaEnd& pcscf) {
    Mechanisms out;
    int preference = 999;
    for (const auto& algorithms : own) {
        out.push_back({.name = std::string(kIpsec),
                       .parameters = {{"q", "0." + std::to_string(preference)},
                                      {"alg", algorithms.integrity},
                                      {"ealg", algorithms.encryption},
                                      {"prot", "esp"},
                                      {"mod", "trans"},
                                      {"spi-c", std::to_string(pcscf.spi_client)},
                                      {"spi-s", std::to_string(pcscf.spi_server)},
                                      {"port-c", std::to_string(pcscf.port_client)},
                                      {"port-s", std::to_string(pcscf.port_server)}}});
        --preference;
    }
    return out;
}

} // namespace pcscf
