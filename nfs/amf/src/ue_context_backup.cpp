#include "ue_context_backup.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uri.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace amf {
namespace {

using namespace std::chrono_literals;
using nlohmann::json;
namespace mp = sbi_core::multipart;

constexpr const char* kBlock = "ue-context";
constexpr auto kGather = 200ms; // several changes of one procedure become one write
constexpr auto kAgain = 5s;     // after a failure
// Added to the downlink NAS COUNT: messages sent between two copies. A UE takes a higher COUNT, not
// a lower one (TS 24.501 4.4.3.2).
constexpr std::uint32_t kCountsAhead = 32;

json equals(const char* tag, const std::string& value) {
    return json::object({{"op", "EQ"}, {"tag", tag}, {"value", value}});
}

} // namespace

tl::expected<ContextBackupSettings, std::string> parse_context_backup(const json& setting) {
    ContextBackupSettings out;
    try {
        out.enabled = setting.value("enabled", false);
        out.udsf_base_url = setting.value("udsf_base_url", "");
        out.realm_id = setting.value("realm_id", "");
        out.storage_id = setting.value("storage_id", "");
        out.kek_file = setting.value("kek_file", "");
        const auto ttl = setting.value("ttl_seconds", std::int64_t{86400});
        const auto timeout = setting.value("timeout_ms", std::int64_t{1000});
        if (ttl < 60 || ttl > 31'536'000) {
            return tl::make_unexpected("ttl_seconds must be 60 to 31536000");
        }
        if (timeout < 1 || timeout > 30000) {
            return tl::make_unexpected("timeout_ms must be 1 to 30000");
        }
        out.ttl = std::chrono::seconds(ttl);
        out.timeout = std::chrono::milliseconds(timeout);
    } catch (const json::exception& e) {
        return tl::make_unexpected(e.what());
    }
    if (out.enabled && (!out.udsf_base_url.starts_with("http") || out.realm_id.empty() ||
                        out.storage_id.empty() || out.kek_file.empty())) {
        return tl::make_unexpected("udsf_base_url, realm_id, storage_id and kek_file are needed");
    }
    return out;
}

std::optional<mp::Encoded> encode_ue_record(const aka_crypto::Aes256Key& key,
                                            const UeCopy& copy,
                                            const std::string& amf,
                                            std::chrono::system_clock::time_point ttl) {
    const auto supi = copy.ue_context.at("supi").get<std::string>();
    const auto text = copy.ue_context.dump();
    // Bound to the UE: a block copied to another UE's record does not open.
    const auto sealed = aka_crypto::aes256gcm_seal(
        key, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}, supi);
    if (!sealed.has_value()) {
        return std::nullopt;
    }
    const json meta{{"ttl", sbi_core::format_rfc3339(ttl)},
                    {"tags",
                     {{"supi", json::array({supi})},
                      {"guti", json::array({copy.guti_id})},
                      {"amf", json::array({amf})}}}};
    mp::Part block{"application/octet-stream", kBlock, {sealed->begin(), sealed->end()}};
    block.content_transfer_encoding = "binary";
    return mp::encode_subtype(
        "mixed", {mp::Part{"application/json", "meta", meta.dump()}, std::move(block)});
}

tl::expected<TransferredUe, std::string> read_ue_record(const aka_crypto::Aes256Key& key,
                                                        const std::string& content_type,
                                                        const std::string& body) {
    const auto parts = mp::parse_any(content_type, body);
    if (!parts.has_value()) {
        return tl::make_unexpected("an unreadable record: " + parts.error());
    }
    std::string supi;
    for (const auto& part : *parts) {
        const auto id = part.content_id.value_or("");
        if (id.ends_with("meta")) {
            const auto meta = json::parse(part.body, nullptr, false);
            const auto tag = json::json_pointer("/tags/supi/0");
            if (meta.is_object() && meta.contains(tag) && meta.at(tag).is_string()) {
                supi = meta.at(tag).get<std::string>();
            }
        } else if (id.ends_with(kBlock)) {
            const auto text = aka_crypto::aes256gcm_open(
                key,
                {reinterpret_cast<const std::uint8_t*>(part.body.data()), part.body.size()},
                supi);
            if (!text.has_value()) {
                return tl::make_unexpected("a record that the kek_file does not open");
            }
            const auto context = json::parse(text->begin(), text->end(), nullptr, false);
            auto ue = read_transferred_ue(context);
            if (ue.has_value()) {
                ue->security.downlink_count += kCountsAhead;
            }
            return ue;
        }
    }
    return tl::make_unexpected("a record without a UE context");
}

UeContextBackup::UeContextBackup(ContextBackupSettings settings,
                                 const aka_crypto::Aes256Key& key,
                                 std::string amf,
                                 sbi_core::http2::TlsConfig tls,
                                 Look look)
    : settings_(std::move(settings)), key_(key), amf_(std::move(amf)), look_(std::move(look)),
      client_(std::move(tls)) {
    client_.set_timeouts(settings_.timeout, settings_.timeout);
    thread_ = std::jthread([this](const std::stop_token& stop) { run(stop); });
}

UeContextBackup::~UeContextBackup() = default;

std::string UeContextBackup::records() const {
    return settings_.udsf_base_url + "/nudsf-dr/v1/" +
           sbi_core::uri::encode_path_segment(settings_.realm_id) + "/" +
           sbi_core::uri::encode_path_segment(settings_.storage_id) + "/records";
}

void UeContextBackup::changed(const std::string& supi) {
    {
        const std::lock_guard lock(mutex_);
        if (!waiting_.insert(supi).second) {
            return; // the write that waits reads the newest
        }
        due_.emplace(Clock::now() + kGather, supi);
    }
    cv_.notify_one();
}

void UeContextBackup::run(const std::stop_token& stop) {
    bool failing = false;
    while (!stop.stop_requested()) {
        std::string supi;
        {
            std::unique_lock lock(mutex_);
            if (!cv_.wait(lock, stop, [this] { return !due_.empty(); })) {
                return;
            }
            const auto first = due_.begin()->first;
            if (first > Clock::now()) {
                cv_.wait_until(lock, stop, first, [&] { return due_.begin()->first < first; });
                continue;
            }
            supi = due_.begin()->second;
            due_.erase(due_.begin());
            waiting_.erase(supi);
        }
        bool done = false;
        try {
            const auto now = look_(supi);
            done = !now.registered ? remove(supi) : now.copy && store(supi, *now.copy);
            if (now.registered && !now.copy) {
                done = true; // its next change brings the rest
            }
        } catch (const std::exception& e) {
            spdlog::error(
                "amf: the context of SUPI {} was not read for its copy: {}", supi, e.what());
        }
        if (done != !failing) {
            failing = !done;
            if (failing) {
                spdlog::error("amf: the UDSF does not take UE contexts; they are sent again");
            } else {
                spdlog::info("amf: the UDSF takes UE contexts again");
            }
        }
        if (!done) {
            const std::lock_guard lock(mutex_);
            if (waiting_.insert(supi).second) {
                due_.emplace(Clock::now() + kAgain, supi);
            }
        }
    }
}

bool UeContextBackup::store(const std::string& supi, const UeCopy& copy) {
    const auto record =
        encode_ue_record(key_, copy, amf_, std::chrono::system_clock::now() + settings_.ttl);
    if (!record.has_value()) {
        return false;
    }
    sbi_core::http2::ClientRequest req;
    req.method = "PUT";
    req.url = records() + "/" + sbi_core::uri::encode_path_segment(supi);
    req.headers.emplace("content-type", record->content_type_header);
    req.body = record->body;
    const auto resp = client_.send(req);
    return resp.has_value() && resp->status / 100 == 2;
}

bool UeContextBackup::remove(const std::string& supi) {
    // Only the copy of this AMF: the UE may be at another one of the set by now.
    const json filter{{"cond", "AND"},
                      {"units", json::array({equals("supi", supi), equals("amf", amf_)})}};
    sbi_core::http2::ClientRequest req;
    req.method = "DELETE";
    req.url = records() + "?filter=" + sbi_core::uri::encode_query_value(filter.dump());
    const auto resp = client_.send(req);
    return resp.has_value() && (resp->status / 100 == 2 || resp->status == 404);
}

tl::expected<TransferredUe, std::string> UeContextBackup::find(const std::string& guti_id) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url = records() + "?retrieve-records=META_AND_BLOCKS&filter=" +
              sbi_core::uri::encode_query_value(equals("guti", guti_id).dump());
    const auto resp = client_.send(req);
    if (!resp.has_value()) {
        return tl::make_unexpected("the UDSF did not answer: " + resp.error());
    }
    if (resp->status != 200) {
        return tl::make_unexpected(resp->status == 204
                                       ? std::string("the UDSF does not know it")
                                       : "the UDSF answered " + std::to_string(resp->status));
    }
    const auto type = resp->headers.find("content-type");
    return read_ue_record(
        key_, type == resp->headers.end() ? std::string() : type->second, resp->body);
}

} // namespace amf
