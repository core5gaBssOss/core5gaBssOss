#pragma once

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>

#include "nf_config/state_map.hpp"

namespace smf {

// The places that this SMF's PDU sessions hold in their network slices at the NSACF (TS 23.501
// 5.15.11.2, Nnsacf_NSAC NumOfPDUsUpdate). A place is taken before a session is set up and given
// back when it has ended or its set-up failed; an NSACF that does not answer is asked again until
// it does. The NSACF knows a place by SUPI, PDU session ID and slice, so a new session with the ID
// of an old one has the same place: it is given back with the last of them. Thread-safe.
class SlicePlaces {
public:
    // Sends a PduACRequestData. False when it has to be sent again.
    using Send = std::function<bool(const nlohmann::json& request)>;

    // With a StateMap, places that are still to be given back survive a restart.
    explicit SlicePlaces(Send give_back, nf_config::StateMap* state = nullptr);

    // One session's hold on its place, given back at the end of the scope unless the set-up made a
    // session of it.
    class Hold {
    public:
        Hold(SlicePlaces& places, nlohmann::json place)
            : places_(places), place_(std::move(place)) {
            places_.take(place_);
        }
        ~Hold() {
            if (!kept_) {
                places_.give_back(place_);
            }
        }
        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;
        void keep() { kept_ = true; }

    private:
        SlicePlaces& places_;
        nlohmann::json place_;
        bool kept_ = false;
    };

    // The place of an SM context or of an SmContextCreateData: both name its parts alike.
    static nlohmann::json place_of(const nlohmann::json& session);

    // Before the NSACF is asked for the place. Waits for the answer to a request that gives the
    // same place back, so that the NSACF has the two in this order.
    void take(const nlohmann::json& place);
    void give_back(const nlohmann::json& place) noexcept;

private:
    void run(const std::stop_token& stop);

    Send send_;
    nf_config::StateMap* state_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::map<std::string, int> holds_;
    std::map<std::string, nlohmann::json> to_give_back_;
    std::set<std::string> on_the_way_;
    std::jthread worker_; // last: ends before what it uses
};

} // namespace smf
