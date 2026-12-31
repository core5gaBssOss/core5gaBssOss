#include "told_messages.hpp"

#include "sbi_core/told_parameters.hpp"

#include <spdlog/spdlog.h>

#include <optional>

#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/ngap_json.hpp"

namespace amf {

using nlohmann::json;

namespace {

constexpr const char* kProtocol = "NGAP";
constexpr std::size_t kMostWaiting = 16; // of one UE, until its SUPI is known

std::optional<std::uint32_t> ran_ue_id_in(const json& content) {
    for (const char* at : {"/RAN-UE-NGAP-ID", "/UE-NGAP-IDs/uE-NGAP-ID-pair/rAN-UE-NGAP-ID"}) {
        const json::json_pointer pointer(at);
        if (content.contains(pointer)) {
            return content.at(pointer).get<std::uint32_t>();
        }
    }
    return std::nullopt;
}

} // namespace

std::shared_ptr<ToldMessages::Ue> ToldMessages::starts(std::uint32_t ran_ue_id) {
    const std::lock_guard lock(mutex_);
    return ues_[ran_ue_id] = std::make_shared<Ue>();
}

std::shared_ptr<ToldMessages::Ue> ToldMessages::of(std::uint32_t ran_ue_id) {
    const std::lock_guard lock(mutex_);
    auto& ue = ues_[ran_ue_id];
    if (ue == nullptr) {
        ue = std::make_shared<Ue>();
    }
    return ue;
}

void ToldMessages::ends(std::uint32_t ran_ue_id) {
    const std::lock_guard lock(mutex_);
    ues_.erase(ran_ue_id);
}

void ToldMessages::message(const NGAP_PDU_t& pdu) {
    const auto told = told_ ? told_() : nullptr;
    const auto name = told != nullptr ? ::ngap::message_name(pdu) : "";
    if (name.empty() || !told->wants(kProtocol, name)) {
        return;
    }
    auto content = ::ngap::message_json(pdu);
    const auto ran_ue_id = ran_ue_id_in(content);
    if (!ran_ue_id.has_value()) {
        told->tell_message(kProtocol, name, content, "");
        return;
    }
    std::shared_ptr<Ue> ue;
    {
        const std::lock_guard lock(mutex_);
        const auto it = ues_.find(*ran_ue_id);
        ue = it == ues_.end() ? nullptr : it->second;
    }
    std::string supi;
    if (ue != nullptr) {
        const std::lock_guard lock(ue->mutex);
        if (ue->supi.empty()) {
            if (ue->waiting.size() < kMostWaiting) {
                ue->waiting.emplace_back(name, std::move(content));
            }
            return;
        }
        supi = ue->supi;
    }
    told->tell_message(kProtocol, name, content, supi);
}

void ToldMessages::message(const std::vector<std::uint8_t>& bytes) {
    try {
        const auto told = told_ ? told_() : nullptr;
        if (told == nullptr || !told->wants(kProtocol)) {
            return; // the usual case costs nothing
        }
        const std::unique_ptr<NGAP_PDU_t, void (*)(NGAP_PDU_t*)> pdu(
            ::ngap::decode_pdu(bytes), [](NGAP_PDU_t* p) { ASN_STRUCT_FREE(asn_DEF_NGAP_PDU, p); });
        if (pdu != nullptr) {
            message(*pdu);
        }
    } catch (const std::exception& e) {
        spdlog::warn("amf: parameters of a message are not told: {}", e.what());
    }
}

void ToldMessages::is(Ue& ue, const std::string& supi) const {
    std::vector<std::pair<std::string, json>> waited;
    {
        const std::lock_guard lock(ue.mutex);
        // A SUCI only says that the UDM has not told yet who it is.
        if (supi.empty() || supi.starts_with("suci-") || ue.supi == supi) {
            return;
        }
        ue.supi = supi;
        waited.swap(ue.waiting);
    }
    const auto told = told_ ? told_() : nullptr;
    for (const auto& [name, content] : waited) {
        if (told != nullptr) {
            told->tell_message(kProtocol, name, content, supi);
        }
    }
}

} // namespace amf
