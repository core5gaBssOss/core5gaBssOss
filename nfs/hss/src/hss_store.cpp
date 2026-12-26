#include "hss_store.hpp"

#include "sbi_core/uuid.hpp"

#include <regex>

#include "TS29562_Nhss_gbaSDM.hpp"
#include "aka_crypto/hex.hpp"

namespace hss {

namespace {

std::uint64_t sqn_to_u64(const aka_crypto::Sqn& sqn) {
    std::uint64_t v = 0;
    for (const auto b : sqn) {
        v = (v << 8) | b;
    }
    return v;
}

aka_crypto::Sqn u64_to_sqn(std::uint64_t v) {
    aka_crypto::Sqn out{};
    for (int i = 5; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v & 0xFF);
        v >>= 8;
    }
    return out;
}

template <std::size_t N>
tl::expected<std::array<std::uint8_t, N>, std::string> hex_field(const nlohmann::json& j,
                                                                 const char* key) {
    if (!j.contains(key) || !j.at(key).is_string()) {
        return tl::unexpected(std::string(key) + " is missing or not a string");
    }
    const auto v = aka_crypto::from_hex<N>(j.at(key).get<std::string>());
    if (!v) {
        return tl::unexpected(std::string(key) + " is not " + std::to_string(N * 2) +
                              " hexadecimal digits");
    }
    return *v;
}

} // namespace

aka_crypto::Sqn sqn_add(const aka_crypto::Sqn& sqn, std::uint64_t n) {
    return u64_to_sqn((sqn_to_u64(sqn) + n) & 0xFFFFFFFFFFFFULL);
}

tl::expected<Subscriber, std::string> parse_subscriber(const nlohmann::json& j) {
    if (!j.is_object()) {
        return tl::unexpected(std::string("a subscriber is not an object"));
    }
    Subscriber s;
    // TS29563_Nhss_UEAU.yaml AvGenerationRequest.imsi: '^[0-9]{5,15}$'.
    static const std::regex kImsi("^[0-9]{5,15}$");
    s.imsi = j.value("imsi", std::string{});
    if (!std::regex_match(s.imsi, kImsi)) {
        return tl::unexpected("imsi '" + s.imsi + "' is not 5 to 15 digits");
    }
    const auto k = hex_field<16>(j, "k");
    if (!k) {
        return tl::unexpected(s.imsi + ": " + k.error());
    }
    s.k = *k;
    // OPc, or OP from which OPc is derived (TS 35.206 4.1), as the operator holds it.
    if (j.contains("opc")) {
        const auto opc = hex_field<16>(j, "opc");
        if (!opc) {
            return tl::unexpected(s.imsi + ": " + opc.error());
        }
        s.opc = *opc;
    } else {
        const auto op = hex_field<16>(j, "op");
        if (!op) {
            return tl::unexpected(s.imsi + ": neither opc nor op: " + op.error());
        }
        s.opc = aka_crypto::derive_opc(s.k, *op);
    }
    const auto amf = hex_field<2>(j, "amf");
    if (!amf) {
        return tl::unexpected(s.imsi + ": " + amf.error());
    }
    s.amf = *amf;
    const auto sqn = hex_field<6>(j, "sqn");
    if (!sqn) {
        return tl::unexpected(s.imsi + ": " + sqn.error());
    }
    s.sqn = *sqn;
    if (j.contains("ueContextInPgwData")) {
        s.ue_context_in_pgw_data = j.at("ueContextInPgwData");
    }
    if (j.contains("imei")) {
        s.imei = j.at("imei").get<std::string>();
    }
    if (j.contains("imeisv")) {
        s.imeisv = j.at("imeisv").get<std::string>();
    }
    if (j.contains("servingNodes")) {
        const auto& n = j.at("servingNodes");
        s.serving.mme = n.value("mme", false);
        s.serving.sgsn = n.value("sgsn", false);
        s.serving.msc_vlr = n.value("mscVlr", false);
    }
    s.allowed_mtc_providers = j.value("allowedMtcProviders", std::vector<std::string>{});
    if (const auto gba = j.find("gba"); gba != j.end()) {
        try {
            s.gba.impi = gba->value("impi", "");
            s.gba.msisdn = gba->value("msisdn", "");
            if (gba->contains("guss")) {
                s.gba.guss = gba->at("guss").get<sbi_gen::Guss>();
            }
        } catch (const nlohmann::json::exception& e) {
            return tl::unexpected(s.imsi + ": gba: " + e.what());
        }
    }
    return s;
}

SubscriberStore::SubscriberStore(std::vector<Subscriber> subscribers) {
    for (auto& s : subscribers) {
        auto imsi = s.imsi;
        if (!s.gba.impi.empty()) {
            imsi_by_impi_.insert_or_assign(s.gba.impi, imsi);
        }
        if (!s.gba.msisdn.empty()) {
            imsi_by_msisdn_.insert_or_assign(s.gba.msisdn, imsi);
        }
        by_imsi_.insert_or_assign(std::move(imsi), std::move(s));
    }
}

std::optional<GbaData> SubscriberStore::gba_of(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    return it == by_imsi_.end() ? std::nullopt : std::optional(it->second.gba);
}

// Both maps are only written by the constructor.
std::optional<std::string> SubscriberStore::imsi_of_impi(const std::string& impi) const {
    const auto it = imsi_by_impi_.find(impi);
    return it == imsi_by_impi_.end() ? std::nullopt : std::optional(it->second);
}

std::optional<std::string> SubscriberStore::imsi_of_msisdn(const std::string& msisdn) const {
    const auto it = imsi_by_msisdn_.find(msisdn);
    return it == imsi_by_msisdn_.end() ? std::nullopt : std::optional(it->second);
}

bool SubscriberStore::exists(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    return by_imsi_.contains(imsi);
}

std::optional<AvMaterial> SubscriberStore::next_av_material(const std::string& imsi) {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    AvMaterial m{it->second.k, it->second.opc, it->second.amf, it->second.sqn};
    it->second.sqn = sqn_add(it->second.sqn, 1);
    return m;
}

std::optional<bool> SubscriberStore::resynchronise(const std::string& imsi,
                                                   const aka_crypto::Key128& rand,
                                                   const aka_crypto::Auts& auts) {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    const auto sqn_ms =
        aka_crypto::verify_and_decode_auts(it->second.opc, it->second.k, rand, auts);
    if (!sqn_ms) {
        return false;
    }
    it->second.sqn = sqn_add(*sqn_ms, 0x10000);
    return true;
}

tl::expected<nlohmann::json, LookupError>
SubscriberStore::ue_context_in_pgw_data(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return tl::unexpected(LookupError::UserNotFound);
    }
    if (!it->second.ue_context_in_pgw_data) {
        return tl::unexpected(LookupError::DataNotFound);
    }
    return *it->second.ue_context_in_pgw_data;
}

std::optional<CancelledNodes> SubscriberStore::deregister_serving_nodes(const std::string& imsi,
                                                                        const std::string& reason) {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    auto& n = it->second.serving;
    // TS 29.563 5.4.2.2.2 step 1, per DeregistrationReason:
    //   UE_INITIAL_AND_SINGLE_REGISTRATION   MME/SGSN, and the MSC/VLR if one is registered
    //   UE_INITIAL_AND_DUAL_REGISTRATION     SGSN
    //   EPS_TO_5GS_MOBILITY                  MME and the MSC/VLR; SGSN
    //   EPS_TO_5GS_MOBILITY_WITHOUT_N26_IWK  SGSN, never the MME
    bool mme = false;
    bool sgsn = false;
    bool vlr = false;
    if (reason == "UE_INITIAL_AND_SINGLE_REGISTRATION" || reason == "EPS_TO_5GS_MOBILITY") {
        mme = sgsn = vlr = true;
    } else if (reason == "UE_INITIAL_AND_DUAL_REGISTRATION" ||
               reason == "EPS_TO_5GS_MOBILITY_WITHOUT_N26_IWK") {
        sgsn = true;
    }
    CancelledNodes c{mme && n.mme, sgsn && n.sgsn, vlr && n.msc_vlr};
    if (c.mme) {
        n.mme = false;
    }
    if (c.sgsn) {
        n.sgsn = false;
    }
    if (c.msc_vlr) {
        n.msc_vlr = false;
    }
    return c;
}

std::optional<std::optional<std::pair<std::optional<std::string>, std::optional<std::string>>>>
SubscriberStore::update_imei(const std::string& imsi,
                             const std::optional<std::string>& imei,
                             const std::optional<std::string>& imeisv) {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    std::optional<std::pair<std::optional<std::string>, std::optional<std::string>>> previous;
    if (it->second.imei || it->second.imeisv) {
        previous = std::make_pair(it->second.imei, it->second.imeisv);
    }
    // The new identity replaces the stored one: the UE's equipment is identified by one or the
    // other (ImeiUpdateInfo's oneOf).
    it->second.imei = imei;
    it->second.imeisv = imeisv;
    return previous;
}

bool SubscriberStore::update_roaming_plmn(const std::string& imsi, const nlohmann::json& plmn_id) {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return false;
    }
    it->second.roaming_plmn = plmn_id;
    return true;
}

std::optional<nlohmann::json> SubscriberStore::roaming_plmn(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    return it == by_imsi_.end() ? std::nullopt : it->second.roaming_plmn;
}

std::optional<ServingNodes> SubscriberStore::serving_nodes(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    return it->second.serving;
}

std::optional<std::vector<std::string>>
SubscriberStore::allowed_mtc_providers(const std::string& imsi) const {
    std::lock_guard lock(mutex_);
    const auto it = by_imsi_.find(imsi);
    if (it == by_imsi_.end()) {
        return std::nullopt;
    }
    return it->second.allowed_mtc_providers;
}

tl::expected<std::string, sbi_core::Refusal> SubscriptionStore::create(const std::string& consumer,
                                                                       Subscription subscription) {
    std::lock_guard lock(mutex_);
    auto id = sbi_core::generate_uuid_v4();
    if (const auto refused = quota_.try_admit(id, consumer)) {
        return tl::unexpected(*refused);
    }
    by_id_.emplace(id, std::move(subscription));
    return id;
}

std::optional<Subscription> SubscriptionStore::get(const std::string& ue_id,
                                                   const std::string& id) const {
    std::lock_guard lock(mutex_);
    const auto it = by_id_.find(id);
    if (it == by_id_.end() || it->second.ue_id != ue_id) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<std::pair<std::string, nlohmann::json>>
SubscriptionStore::of_ue(const std::string& ue_id) const {
    const std::scoped_lock lock(mutex_);
    std::vector<std::pair<std::string, nlohmann::json>> out;
    for (const auto& [id, sub] : by_id_) {
        if (sub.ue_id == ue_id) {
            out.emplace_back(id, sub.data);
        }
    }
    return out;
}

bool SubscriptionStore::replace(const std::string& ue_id,
                                const std::string& id,
                                nlohmann::json data) {
    std::lock_guard lock(mutex_);
    const auto it = by_id_.find(id);
    if (it == by_id_.end() || it->second.ue_id != ue_id) {
        return false;
    }
    it->second.data = std::move(data);
    return true;
}

bool SubscriptionStore::remove(const std::string& ue_id, const std::string& id) {
    std::lock_guard lock(mutex_);
    const auto it = by_id_.find(id);
    if (it == by_id_.end() || it->second.ue_id != ue_id) {
        return false;
    }
    by_id_.erase(it);
    quota_.release(id);
    return true;
}

std::string PpDataStore::key(const std::string& ue_id, const std::string& af_instance_id) {
    // '\n' cannot occur in either decoded path segment the router hands over.
    return ue_id + '\n' + af_instance_id;
}

tl::expected<bool, sbi_core::Refusal> PpDataStore::put(const std::string& consumer,
                                                       const std::string& ue_id,
                                                       const std::string& af_instance_id,
                                                       nlohmann::json entry) {
    std::lock_guard lock(mutex_);
    const auto k = key(ue_id, af_instance_id);
    const bool created = !entries_.contains(k);
    if (created) {
        if (const auto refused = quota_.try_admit(k, consumer)) {
            return tl::unexpected(*refused);
        }
    }
    entries_.insert_or_assign(k, std::move(entry));
    return created;
}

std::optional<nlohmann::json> PpDataStore::get(const std::string& ue_id,
                                               const std::string& af_instance_id) const {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(key(ue_id, af_instance_id));
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(std::in_place, it->second);
}

bool PpDataStore::remove(const std::string& ue_id, const std::string& af_instance_id) {
    std::lock_guard lock(mutex_);
    const auto k = key(ue_id, af_instance_id);
    if (entries_.erase(k) == 0) {
        return false;
    }
    quota_.release(k);
    return true;
}

} // namespace hss
