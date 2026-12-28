#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nf_config/state_map.hpp"

// Private to nfs/smf -- not shared with any other NF, per CLAUDE.md's "no NF includes another NF's
// private headers" rule.
//
// Backs the /sm-contexts collection (TS29502_Nsmf_PDUSession.yaml): CreateSMContext assigns a new
// smContextRef (SMF generates it, unlike AMF's ueContextId which is client-supplied -- see
// PostSmContexts' Location header: "{apiRoot}/nsmf-pdusession/<apiVersion>/sm-contexts/
// {smContextRef}"); RetrieveSMContext/UpdateSMContext/ReleaseSMContext look it up by that
// server-assigned ref. In-memory only, no persistence across restarts -- same disclosed
// simplification as nfs/nrf/src/registry.hpp (ADR-0015) and nfs/amf/src/ue_context_store.hpp.

namespace smf {

class SmContextStore {
public:
    // With a StateMap the entries survive a restart (ADR-0873). `first_id` is then above every
    // earlier one, so an old ID never names a new entry.
    explicit SmContextStore(nf_config::StateMap* state = nullptr, std::uint64_t first_id = 1);

    // Assigns and returns a new smContextRef, stores context under it.
    std::string create(nlohmann::json context);

    std::optional<nlohmann::json> get(const std::string& sm_context_ref);

    // Replaces the stored context for an existing ref. Returns false if the ref doesn't exist.
    bool update(const std::string& sm_context_ref, nlohmann::json context);

    // Sets the members of `changes` in the stored context and leaves the others as they are now
    // (ADR-0953): for a caller whose own copy may be older. Returns false if the ref doesn't exist.
    bool merge(const std::string& sm_context_ref, const nlohmann::json& changes);

    bool remove(const std::string& sm_context_ref);

    // ADR-0962: the SM contexts of this UE's PDU session.
    std::vector<std::string> of_session(const std::string& supi, int pdu_session_id);

    // A copy of every live SM context, for the QOS_MON producer to iterate (ADR-0379).
    std::vector<nlohmann::json> snapshot();

    // ADR-0662: the same, each with its smContextRef, for the Nsmf_EventExposure UPF_EVENT relay.
    std::vector<std::pair<std::string, nlohmann::json>> snapshot_with_refs();

private:
    std::mutex mutex_;
    void index_locked(const std::string& ref, const nlohmann::json& context);

    std::unordered_map<std::string, nlohmann::json> contexts_;
    std::unordered_map<std::string, std::set<std::string>> by_session_; // SUPI/PDU session ID
    std::uint64_t next_id_;
    nf_config::StateMap* state_;
};

} // namespace smf
