// The life of network slice subnets (NetworkSliceSubnet) or network slices (NetworkSlice) at their
// producer: allocation, change, release, feasibility and reservation (TS 28.531 5.1, 7.3 to 7.14;
// TS 28.541 6.3.37 to 6.3.40; ADR-0935). What a slice is made of is the Realizer's.
#pragma once

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "mns_core/objects.hpp"
#include "mns_core/prov_mns.hpp"

namespace mns {

// The names in TS28541_SliceNrm.yaml.
struct SliceNames {
    std::string instance;        // the object class of a slice
    std::string controller;      // the class of what a consumer asked for
    std::string input;           // the controller's profile
    std::string profile_id;      // in the controller and in the profile
    std::string instance_ref;    // of the controller
    std::string profiles;        // of the slice
    std::string controllers_ref; // of the slice
};
const SliceNames& subnet_names();
const SliceNames& slice_names();

struct SliceInstance {
    std::string dn;
    std::string key;
    std::vector<nlohmann::json> profiles; // those that are not locked; never empty

    bool operator==(const SliceInstance&) const = default;
};

struct Outcome {
    enum class State { Done, Waiting, Failed };
    State state = State::Done;
    std::string info = {};                                // why it waits or failed
    nlohmann::json attributes = nlohmann::json::object(); // for the slice's object
};

class Realizer {
public:
    virtual ~Realizer() = default;

    // What a slice is known by, from a valid profile: profiles with the same key are for the same
    // slice. A Problem for a profile that this producer cannot read or never offers.
    virtual Result<std::string> key_of(const nlohmann::json& profile) const = 0;
    virtual bool shared(const nlohmann::json& profile) const = 0;
    // Why `profile` cannot be had besides `others`; nullopt when it can.
    virtual std::optional<std::string>
    infeasible(const nlohmann::json& profile, const std::vector<nlohmann::json>& others) const = 0;
    // Makes the network have exactly these slices, and says for each DN what came of it. Called
    // from one thread, again and again: what is right already stays as it is.
    virtual std::map<std::string, Outcome> apply(const std::vector<SliceInstance>& wanted) = 0;
};

class SliceProducer final : public Objects {
public:
    struct Settings {
        std::chrono::milliseconds again{30000}; // between two looks at the network
        std::chrono::milliseconds soon{2000};   // the same while a slice waits for it
        bool reservations = true;               // by feasibility jobs
        std::chrono::seconds longest_reservation{86400};
        std::size_t max_objects = 1000;
    };

    // `capabilities`: a class of objects that a consumer can only read, already in the store.
    SliceProducer(const SliceNames& names,
                  ObjectStore& store,
                  Realizer& realizer,
                  Settings settings,
                  std::set<std::string> read_only_classes = {});

    // AllocateNsi and AllocateNssi (TS 28.531 6.5.1, 6.5.3): the ID of the profile. The rest goes
    // on in the background; the controller object tells how far it is.
    Result<std::string> allocate(const nlohmann::json& profile);
    // DeallocateNsi and DeallocateNssi (6.5.2, 6.5.4).
    Result<void> deallocate(const std::string& profile_id, const std::string& instance_dn);

    std::optional<nlohmann::json> attributes(const std::string& dn) override;
    std::vector<std::string> below(const std::string& dn) override { return store_.below(dn); }
    std::optional<std::set<std::string>> writable(const std::string& object_class) override;
    Result<std::string> create(const std::string& parent,
                               const std::string& object_class,
                               const std::optional<std::string>& id,
                               const nlohmann::json& attributes) override;
    Result<void> change(const std::string& dn, const nlohmann::json& attributes) override;
    Result<void> remove(const std::string& dn) override;

private:
    Result<nlohmann::json> new_controller(const nlohmann::json& profile, const std::string& state);
    Result<nlohmann::json> judged_job(const std::string& dn,
                                      const nlohmann::json& attributes) const;
    std::optional<nlohmann::json> seen_now(const std::string& dn) const;
    std::vector<nlohmann::json> taken(const std::string& except_id) const;
    std::string instance_of(const std::string& key) const; // empty: none has it
    void renew_instance(const std::string& dn);
    std::vector<SliceInstance> wanted() const;
    void set_outcome(const std::string& instance, const Outcome& outcome);
    void wake();
    void run(const std::stop_token& stop);

    const SliceNames names_;
    ObjectStore& store_;
    Realizer& realizer_;
    const Settings settings_;
    const std::set<std::string> read_only_;
    std::mutex mutex_; // over changes of the store that belong together
    std::condition_variable_any changed_;
    std::uint64_t change_ = 1;
    std::jthread worker_; // last member
};

// POST {root} and DELETE {root}/{id}?{dn_query}= of TS28531_NSSProvMnS.yaml and
// TS28531_NSProvMnS.yaml.
void add_profile_routes(sbi_core::http2::Server& server,
                        SliceProducer& producer,
                        const std::set<std::string>& managers,
                        const std::string& self_base,
                        const std::string& root,
                        const std::string& dn_query);

} // namespace mns
