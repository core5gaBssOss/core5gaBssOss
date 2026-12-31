#include "told_messages.hpp"

#include "sbi_core/told_parameters.hpp"

#include <spdlog/spdlog.h>

#include <charconv>
#include <deque>
#include <optional>
#include <unordered_map>

#include "nas_json/nas_json.hpp"
#include "ngap_core/ngap_codec.hpp"
#include "ngap_core/ngap_json.hpp"

namespace amf {

using nlohmann::json;

namespace {

constexpr const char* kProtocol = "NGAP";
constexpr const char* kNas = "NAS";
constexpr std::size_t kMostWaiting = 32; // of one UE, until its SUPI is known
constexpr std::size_t kMostHalves = 2000;

using Bytes = std::vector<std::uint8_t>;
using Ue = ToldMessages::Ue;

void tell(const sbi_core::ToldParameters& told,
          const char* protocol,
          const std::string& name,
          json content,
          Ue* ue) {
    std::string supi;
    if (ue != nullptr) {
        const std::lock_guard lock(ue->mutex);
        if (ue->supi.empty()) {
            if (ue->waiting.size() < kMostWaiting) {
                ue->waiting.push_back({protocol, name, std::move(content)});
            }
            return;
        }
        supi = ue->supi;
    }
    told.tell_message(protocol, name, content, supi);
}

void tell_nas(const sbi_core::ToldParameters& told, const Bytes& plain, Ue* ue) {
    for (auto& [name, elements] : nas_json::messages(plain)) {
        if (told.wants(kNas, name)) {
            tell(told, kNas, name, std::move(elements), ue);
        }
    }
}

// The ciphered messages of all UEs: what was in one, and whose it is. Either half comes first. A
// message stays known after they met, since the AMF may read it more than once.
class Meeting {
public:
    // Both halves, once.
    std::optional<std::pair<Bytes, std::shared_ptr<Ue>>>
    comes(const Bytes& pdu, const Bytes* plain, std::shared_ptr<Ue> ue) {
        std::string key(pdu.begin(), pdu.end());
        const std::lock_guard lock(mutex_);
        const auto [it, first] = halves_.try_emplace(std::move(key));
        if (first) {
            order_.push_back(it->first);
            if (order_.size() > kMostHalves) {
                halves_.erase(order_.front());
                order_.pop_front();
            }
        }
        auto& [known_plain, known_ue, met] = it->second;
        if (met) {
            return std::nullopt;
        }
        if (plain != nullptr) {
            known_plain = *plain;
        }
        if (ue != nullptr) {
            known_ue = std::move(ue);
        }
        if (known_plain.empty() || known_ue == nullptr) {
            return std::nullopt;
        }
        met = true;
        return std::pair{std::exchange(known_plain, {}), std::exchange(known_ue, nullptr)};
    }

private:
    struct Half {
        Bytes plain;
        std::shared_ptr<Ue> ue;
        bool met = false;
    };
    std::mutex mutex_;
    std::unordered_map<std::string, Half> halves_;
    std::deque<std::string> order_;
};

Meeting& meeting() {
    static Meeting one;
    return one;
}

// The NAS messages in an NGAP message: its members NAS-PDU, pDUSessionNAS-PDU and the like.
void find_nas(const json& in, std::vector<Bytes>& out) {
    for (const auto& [name, value] : in.items()) {
        if (value.is_structured()) {
            find_nas(value, out);
        } else if (value.is_string() && in.is_object() && name.ends_with("NAS-PDU")) {
            const auto& hex = value.get_ref<const std::string&>();
            Bytes bytes(hex.size() / 2);
            for (std::size_t i = 0; i < bytes.size(); ++i) {
                std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, bytes[i], 16);
            }
            out.push_back(std::move(bytes));
        }
    }
}

constexpr std::size_t kEnvelope = 7; // TS 24.501 9.1.1: before the message inside

void nas_of_ue(const sbi_core::ToldParameters& told,
               const Bytes& pdu,
               const std::shared_ptr<Ue>& ue) {
    if (pdu.size() < 3) {
        return;
    }
    const auto protection = pdu[1] & 0x0fU; // 9.3: 1 and 3 are not ciphered, 2 and 4 are
    bool ciphered = protection == 2 || protection == 4;
    if (!ciphered) {
        const auto plain =
            protection == 0 || pdu.size() < kEnvelope
                ? pdu
                : Bytes(pdu.begin() + static_cast<std::ptrdiff_t>(kEnvelope), pdu.end());
        tell_nas(told, plain, ue.get());
        ciphered = nas_json::has_ciphered_part(plain);
    }
    if (ciphered) {
        if (const auto both = meeting().comes(pdu, nullptr, ue)) {
            tell_nas(told, both->first, both->second.get());
        }
    }
}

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
    const bool nas = told != nullptr && told->wants(kNas);
    const bool wanted = !name.empty() && told->wants(kProtocol, name);
    if (!wanted && !nas) {
        return;
    }
    auto content = ::ngap::message_json(pdu);
    const auto ran_ue_id = ran_ue_id_in(content);
    if (!ran_ue_id.has_value()) {
        if (wanted) {
            told->tell_message(kProtocol, name, content, "");
        }
        return;
    }
    std::shared_ptr<Ue> ue;
    {
        const std::lock_guard lock(mutex_);
        const auto it = ues_.find(*ran_ue_id);
        ue = it == ues_.end() ? nullptr : it->second;
    }
    if (nas && ue != nullptr) {
        std::vector<Bytes> inside;
        find_nas(content, inside);
        for (const auto& one : inside) {
            nas_of_ue(*told, one, ue);
        }
    }
    if (wanted) {
        tell(*told, kProtocol, name, std::move(content), ue.get());
    }
}

void ToldMessages::message(const std::vector<std::uint8_t>& bytes) {
    try {
        const auto told = told_ ? told_() : nullptr;
        if (told == nullptr || !(told->wants(kProtocol) || told->wants(kNas))) {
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
    std::vector<Ue::Waiting> waited;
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
    for (const auto& [protocol, name, content] : waited) {
        if (told != nullptr) {
            told->tell_message(protocol, name, content, supi);
        }
    }
}

void ToldMessages::opened(const Told& told, const Bytes& pdu, const Bytes& plain) {
    try {
        const auto now = told ? told() : nullptr;
        if (now == nullptr || !now->wants(kNas)) {
            return; // the usual case costs nothing
        }
        if (const auto both = meeting().comes(pdu, &plain, nullptr)) {
            tell_nas(*now, both->first, both->second.get());
        }
    } catch (const std::exception& e) {
        spdlog::warn("amf: parameters of a NAS message are not told: {}", e.what());
    }
}

} // namespace amf
