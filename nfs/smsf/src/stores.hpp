#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "nf_config/kept_map.hpp"
#include "sms_subscription.hpp"

// Private to nfs/smsf -- not shared with any other NF, per CLAUDE.md's "no NF includes another
// NF's private headers" rule. With a StateMap the contexts are there after a restart
// (ADR-1111).

namespace smsf {

// Backs Nsmsf_SMService's `/ue-contexts/{supi}` resource. Keyed by supi. Value is the raw
// `UeSmsContextData` (TS29540) as JSON plus a real, monotonically-incrementing version number
// used to synthesize the response ETag both PUT (201 create / 204 update) and PATCH declare --
// same "real header, synthetic value" shape as this project's other stores that don't have a
// genuine content-hash ETag source.
class UeSmsContextStore {
public:
    explicit UeSmsContextStore(nf_config::StateMap* state = nullptr) : contexts_(state) {}

    // Returns true if this created a brand-new context (caller responds 201), false if it
    // replaced an existing one (caller responds 204). etag_out always receives the new ETag.
    bool put(const std::string& supi, nlohmann::json context, std::string& etag_out);
    std::optional<nlohmann::json> get(const std::string& supi);
    // Returns the patched value (RFC 6902 JSON Patch via nlohmann::json::patch(), same precedent
    // as nfs/scp's own ScpEventSubscriptionStore::patch), or nullopt if supi doesn't have an
    // active context or the patch itself throws -- both map to the same real 404 in the handler,
    // same conflation nfs/scp's own ModifySubscription already uses.
    std::optional<nlohmann::json> patch(const std::string& supi, const nlohmann::json& patch_ops);
    bool remove(const std::string& supi);

    // ADR-0845: what the user's SMS Management Subscription data allows, kept with the context
    // (TS 23.502 4.13.3.1 step 7c). A context without one allows everything.
    void set_authorization(const std::string& supi, SmsAuthorization authorization);
    SmsAuthorization authorization(const std::string& supi);
    // ADR-0845: an MT SMS for this UE failed since its last registration at the UDM.
    void set_mt_missed(const std::string& supi, bool missed);
    bool mt_missed(const std::string& supi);

private:
    struct Entry {
        nlohmann::json context;
        std::uint64_t version = 1;
        SmsAuthorization authorization;
        bool mt_missed = false;

        friend void to_json(nlohmann::json& j, const Entry& e) {
            j = {{"context", e.context},
                 {"version", e.version},
                 {"mt_allowed", e.authorization.mt_allowed},
                 {"mt_missed", e.mt_missed}};
            if (e.authorization.mo_refusal_rp_cause.has_value()) {
                j["mo_refusal_rp_cause"] = *e.authorization.mo_refusal_rp_cause;
            }
        }
        friend void from_json(const nlohmann::json& j, Entry& e) {
            e.context = j.at("context");
            e.version = j.at("version");
            e.authorization.mt_allowed = j.at("mt_allowed");
            if (j.contains("mo_refusal_rp_cause")) {
                e.authorization.mo_refusal_rp_cause =
                    j.at("mo_refusal_rp_cause").get<std::uint8_t>();
            }
            e.mt_missed = j.at("mt_missed");
        }
    };
    std::mutex mutex_;
    nf_config::KeptMap<Entry> contexts_;
};

// ADR-0845: one Activate / Deactivate at a time per user, since each spans several UDM calls. An
// MT SMS waits for the one in progress: the UDM alerts the SMS-GMSC as soon as the SMSF registers
// (TS 23.540 5.1.8), which is before the UE SMS context exists.
class ActivationGate {
public:
    class Pass {
    public:
        Pass(ActivationGate& gate, std::string supi) : gate_(gate), supi_(std::move(supi)) {}
        ~Pass() { gate_.leave(supi_); }
        Pass(const Pass&) = delete;
        Pass& operator=(const Pass&) = delete;

    private:
        ActivationGate& gate_;
        std::string supi_;
    };

    // Waits for the user's turn; the turn ends with the Pass.
    [[nodiscard]] Pass enter(const std::string& supi);
    // Waits until no Activate / Deactivate is in progress for the user, at most `limit`.
    void wait_idle(const std::string& supi, std::chrono::milliseconds limit);

private:
    void leave(const std::string& supi);
    std::mutex mutex_;
    std::condition_variable cv_;
    std::unordered_set<std::string> busy_;
};

} // namespace smsf
