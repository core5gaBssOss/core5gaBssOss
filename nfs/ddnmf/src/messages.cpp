#include "messages.hpp"

#include "sbi_core/datetime.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <memory>

#include "aka_crypto/hex.hpp"

namespace ddnmf {
namespace {

constexpr std::string_view kNamespace = "urn:3GPP:ns:5GProSe:Discovery:2021";
constexpr std::size_t kMostTransactions = 16;
constexpr std::size_t kMostText = 8192; // TS 24.554 11.2.13: metadata has at most 8192 octets

bool is(const xmlNode* node, std::string_view name) {
    return node->type == XML_ELEMENT_NODE && node->ns != nullptr &&
           reinterpret_cast<const char*>(node->ns->href) == kNamespace &&
           reinterpret_cast<const char*>(node->name) == name;
}

const xmlNode* child(const xmlNode* parent, std::string_view name) {
    for (const auto* node = parent == nullptr ? nullptr : parent->children; node != nullptr;
         node = node->next) {
        if (is(node, name)) {
            return node;
        }
    }
    return nullptr;
}

std::optional<std::string> text(const xmlNode* parent, std::string_view name) {
    const auto* node = child(parent, name);
    if (node == nullptr) {
        return std::nullopt;
    }
    const std::unique_ptr<xmlChar, decltype(xmlFree)> value(xmlNodeGetContent(node), xmlFree);
    std::string out = value ? reinterpret_cast<const char*>(value.get()) : "";
    if (out.size() > kMostText) {
        return std::nullopt;
    }
    return out;
}

std::string_view trimmed(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    return first == std::string_view::npos
               ? std::string_view()
               : value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
}

// Set although it cannot be read: `good` becomes false.
std::optional<std::int64_t>
number(const xmlNode* parent, std::string_view name, std::int64_t most, bool& good) {
    const auto value = text(parent, name);
    if (!value) {
        good = good && child(parent, name) == nullptr;
        return std::nullopt;
    }
    const auto digits = trimmed(*value);
    std::int64_t out = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), out);
    if (error != std::errc() || end != digits.data() + digits.size() || out < 0 || out > most) {
        good = false;
        return std::nullopt;
    }
    return out;
}

std::optional<std::vector<std::uint8_t>> octets(const xmlNode* parent, std::string_view name) {
    const auto value = text(parent, name);
    return value ? aka_crypto::from_hex(std::string(trimmed(*value))) : std::nullopt;
}

std::optional<Plmn> plmn(const xmlNode* parent, std::string_view name, bool& good) {
    const auto* node = child(parent, name);
    if (node == nullptr) {
        return std::nullopt;
    }
    const auto mcc = number(node, "mcc", 999, good);
    const auto mnc = number(node, "mnc", 999, good);
    if (!mcc || !mnc) {
        good = false;
        return std::nullopt;
    }
    return Plmn{.mcc = static_cast<int>(*mcc), .mnc = static_cast<int>(*mnc)};
}

constexpr std::int64_t kMostTransaction = std::int64_t{1} << 53;

std::variant<DiscoveryRequest, MatchReport, Unreadable> discovery(const xmlNode* node,
                                                                  std::int64_t transaction) {
    bool good = true;
    DiscoveryRequest out;
    out.transaction = transaction;
    const auto command = number(node, "command", 255, good);
    const auto application = text(node, "ProSe-Application-ID");
    const auto* identity = child(node, "application-identity");
    const auto os_id = octets(identity, "OS-ID");
    const auto os_app_id = text(identity, "OS-App-ID");
    out.entry =
        static_cast<std::uint32_t>(number(node, "discovery-entry-ID", 65535, good).value_or(0));
    out.timer = number(node, "Requested-Timer", 525600, good);
    out.metadata = text(node, "metadata");
    out.announcing_plmn = plmn(node, "Announcing-PLMN-ID", good);
    if (const auto extension = number(node, "ACE-enabled-indicator", 255, good)) {
        out.extension = static_cast<int>(*extension);
    }
    if (!good || !command || !application || !os_id || os_id->size() != 16 || !os_app_id) {
        return Unreadable{transaction};
    }
    out.command = static_cast<int>(*command);
    out.application_id = trimmed(*application);
    out.os_id = aka_crypto::to_hex(*os_id);
    out.os_app_id = *os_app_id;
    return out;
}

std::variant<DiscoveryRequest, MatchReport, Unreadable> match(const xmlNode* node,
                                                              std::int64_t transaction) {
    bool good = true;
    MatchReport out;
    out.transaction = transaction;
    auto message = octets(node, "ProSe-PC5-discovery-message");
    const auto counter = octets(node, "UTC-based-counter");
    const auto monitored = plmn(node, "Monitored-PLMN-ID", good);
    out.visited_plmn = plmn(node, "VPLMN-ID", good);
    const auto flag = text(node, "Metadata-flag");
    const auto wanted = flag ? trimmed(*flag) : std::string_view();
    if (!good || !message || !counter || counter->size() != 4 || !monitored ||
        (wanted != "true" && wanted != "false" && wanted != "1" && wanted != "0")) {
        return Unreadable{transaction};
    }
    out.message = std::move(*message);
    for (const auto octet : *counter) {
        out.counter = (out.counter << 8U) | octet;
    }
    out.monitored_plmn = *monitored;
    out.metadata = wanted == "true" || wanted == "1";
    return out;
}

std::string escaped(std::string_view value) {
    std::string out;
    for (const char c : value) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            default:
                out += c;
        }
    }
    return out;
}

std::string element(std::string_view name, std::string_view value) {
    std::string out = "<";
    out.append(name).append(">").append(escaped(value)).append("</").append(name).append(">");
    return out;
}
std::string element(std::string_view name, std::int64_t value) {
    return element(name, std::to_string(value));
}

std::string counter_hex(std::int64_t unix_seconds) {
    const auto counter = utc_counter(unix_seconds);
    const std::array<std::uint8_t, 4> out{static_cast<std::uint8_t>(counter >> 24U),
                                          static_cast<std::uint8_t>(counter >> 16U),
                                          static_cast<std::uint8_t>(counter >> 8U),
                                          static_cast<std::uint8_t>(counter)};
    return aka_crypto::to_hex(out);
}

} // namespace

std::optional<Request> parse_request(const std::string& document) {
    const std::unique_ptr<xmlDoc, decltype(&xmlFreeDoc)> doc(
        xmlReadMemory(document.data(),
                      static_cast<int>(document.size()),
                      nullptr,
                      nullptr,
                      XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING),
        &xmlFreeDoc);
    // No DTD: with it come entities.
    if (!doc || doc->intSubset != nullptr || doc->extSubset != nullptr) {
        return std::nullopt;
    }
    const auto* root = xmlDocGetRootElement(doc.get());
    if (root == nullptr || !is(root, "prose-discovery-message")) {
        return std::nullopt;
    }
    Request out;
    const auto* message = child(root, "DISCOVERY_REQUEST");
    if (message == nullptr) {
        message = child(root, "MATCH_REPORT");
        out.match_report = true;
    }
    if (message == nullptr) {
        return std::nullopt;
    }
    for (const auto* node = message->children; node != nullptr; node = node->next) {
        const bool open = is(node, out.match_report ? "match-report" : "discovery-request");
        const bool restricted =
            is(node, out.match_report ? "restricted-match" : "restricted-discovery-request");
        if (!open && !restricted) {
            continue;
        }
        bool good = true;
        const auto transaction = number(node, "transaction-ID", kMostTransaction, good);
        if (!transaction || out.transactions.size() == kMostTransactions) {
            return std::nullopt; // it could not be answered
        }
        if (restricted) {
            out.transactions.emplace_back(Unreadable{*transaction, true});
        } else if (out.match_report) {
            out.transactions.push_back(match(node, *transaction));
        } else {
            out.transactions.push_back(discovery(node, *transaction));
        }
    }
    return out.transactions.empty() ? std::nullopt : std::optional(std::move(out));
}

std::string write_response(bool match_report,
                           const std::vector<Answer>& answers,
                           std::int64_t unix_seconds,
                           int max_offset) {
    // The schema has the answers of one kind together.
    std::string announced;
    std::string monitored;
    std::string matched;
    std::string rejected;
    for (const auto& answer : answers) {
        if (const auto* one = std::get_if<AnnounceAnswer>(&answer)) {
            announced += "<response-announce>" + element("transaction-ID", one->transaction);
            if (const auto& granted = one->granted) {
                announced += element("ProSe-Application-Code", aka_crypto::to_hex(granted->code)) +
                             element("validity-timer-T5060", granted->minutes) +
                             element("discovery-key", aka_crypto::to_hex(granted->key));
            }
            announced += element("discovery-entry-ID", one->entry);
            if (one->granted && one->granted->extension) {
                announced += element("ACE-enabled-indicator", *one->granted->extension);
            }
            announced += "</response-announce>";
        } else if (const auto* filter = std::get_if<MonitorAnswer>(&answer)) {
            monitored += "<response-monitor>" + element("transaction-ID", filter->transaction);
            if (const auto& granted = filter->granted) {
                monitored += "<discovery-filter>" +
                             element("ProSe-Application-Code", aka_crypto::to_hex(granted->code)) +
                             element("ProSe-Application-Mask", aka_crypto::to_hex(granted->mask)) +
                             element("TTL-timer-T5064", granted->minutes) + "</discovery-filter>";
            }
            monitored += element("discovery-entry-ID", filter->entry);
            if (filter->granted && filter->granted->extension) {
                monitored += element("ACE-enabled-indicator", *filter->granted->extension);
            }
            monitored += "</response-monitor>";
        } else if (const auto* ack = std::get_if<MatchAnswer>(&answer)) {
            matched += "<match-ack match-report-refresh-timer-T5074=\"" +
                       std::to_string(ack->refresh_minutes) + "\">" +
                       element("transaction-ID", ack->transaction) +
                       element("ProSe-Application-ID", ack->application_id) +
                       element("validity-timer-T5072", ack->minutes) +
                       element("UTC-based-counter", counter_hex(unix_seconds));
            if (ack->metadata) {
                matched +=
                    element("metadata", *ack->metadata) +
                    element("metadata-index-mask", aka_crypto::to_hex(metadata_index_mask()));
            }
            matched += "</match-ack>";
        } else {
            const auto& no = std::get<Reject>(answer);
            const std::string name = match_report ? "match-reject" : "response-reject";
            rejected +=
                "<" + name + ">" + element("transaction-ID", no.transaction) +
                element("PC3a-control-protocol-cause-value", static_cast<std::int64_t>(no.cause)) +
                "</" + name + ">";
        }
    }
    const std::string name = match_report ? "MATCH_REPORT_ACK" : "DISCOVERY_RESPONSE";
    auto out = std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<prose-discovery-message "
                           "xmlns=\"")
                   .append(kNamespace)
                   .append("\"><" + name + ">") +
               element("Current-Time",
                       sbi_core::format_rfc3339(std::chrono::system_clock::time_point(
                           std::chrono::seconds(unix_seconds))));
    if (!match_report) {
        out += element("Max-Offset", max_offset);
    }
    return out + announced + monitored + matched + rejected + "</" + name +
           "></prose-discovery-message>";
}

} // namespace ddnmf
