#pragma once

// ADR-1105: companies and calls. Nimsas_ImsSessionManagement, TS 29.175 V19.7.0 5.4 and 6.3
// (TS29175_Nimsas_ImsSessionManagement.yaml): the NEF adds a data channel to a running call, takes
// it away again, or starts a call that has nothing but data channels. TS 23.228 V19.8.0 AG.2.
//
// Each change is answered at once and done after it: the DCSF decides (EXTERNAL_SESSION_UPDATE or
// EXTERNAL_SESSION_CREATE) and instructs (ORIGINATE_MEDIA), the MF gives the media (TS 29.176), the
// phones are asked with SIP, and the consumer is told how it ended.
//
// DISCLOSED: one DcMediaPara for each media. A media that is there cannot be changed, only taken
// away, and one request adds or takes away, not both. Whether the user has data channels at all
// only the DCSF knows, so a user without them is told as a failure of the change, not in the first
// answer. The media that the phones have without us (voice) are not shown. Sessions live as long as
// this process, like the calls. The phones are not told that an application asked ("may",
// AG.2.1.0).

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/Uri.hxx>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "calls.hpp"
#include "events.hpp" // Refusal
#include "own_media.hpp"

namespace imsas {

class Sessions {
public:
    using Clock = std::chrono::steady_clock;
    struct Answer {
        int status = 0;
        nlohmann::json body = {};
        std::string location = {}; // of a 201
    };
    struct Needs {
        // Tells the DCSF of this user; true: it took it, after its instructions.
        std::function<bool(const std::string& user, const nlohmann::json& notification)> ask;
        // One request to the MF: method, "/contexts" or the address of a context, body.
        std::function<std::optional<Answer>(
            const std::string& method, const std::string& where, const nlohmann::json& body)>
            mf;
        std::function<void(const std::string& uri, const nlohmann::json& notification)> tell;
        // Where the S-CSCF of this user takes calls; nothing: the user is not registered here.
        std::function<std::optional<resip::Uri>(const std::string& user)> scscf;
        std::function<bool(std::function<void()>)> later; // on another thread; false: no room
        std::function<Clock::time_point()> now = Clock::now;
    };
    struct Created {
        std::string id;
        nlohmann::json info; // ImsSessionInfo
    };

    Sessions(Calls& calls, Needs needs, std::size_t most);

    tl::expected<Created, Refusal> create(const nlohmann::json& wanted);
    // The session as a consumer changes it; also of a call that phones started.
    tl::expected<nlohmann::json, Refusal> get(const std::string& id) const;
    // Nothing: it only took something away.
    tl::expected<std::optional<nlohmann::json>, Refusal> put(const std::string& id,
                                                             const nlohmann::json& wanted);
    std::optional<Refusal> remove(const std::string& id);

    // MediaInstructionData of the DCSF. Outer nothing: no change of this session waits for one.
    std::optional<tl::expected<nlohmann::json, Refusal>> instruct(const std::string& id,
                                                                  const nlohmann::json& data);
    void ended(const Calls::Ended& what); // from Calls
    void tick();                          // about once a second
    std::size_t size() const;

private:
    struct Leg {          // one phone
        std::string call; // its session in Calls
        bool served = true;
        std::string user;
        bool running = false;
    };
    struct Media {
        nlohmann::json info; // MediaInfoExternal
        std::vector<std::size_t> legs;
        std::string context;                       // address at the MF; empty: none yet
        nlohmann::json terminations;               // as the MF gave them, one for each leg
        std::map<std::size_t, std::string> offers; // the text for each leg
    };
    struct Session {
        bool own = false; // started here
        std::string calling, called, user;
        std::string uri, correlation;
        std::vector<Leg> legs;
        std::map<std::string, Media> media; // by mediaCorrectionId
        std::vector<std::string> order;
        bool busy = false;
    };
    struct Job {
        std::string session;
        std::map<std::string, Media> adds;
        std::map<std::string, Media> removes;
        std::size_t leg = 0;
        std::vector<std::size_t> changed; // legs that took it
        int tries = 0;
        bool create = false;
        bool quiet = false; // it only cleans up
        std::string failure;
    };
    using JobRef = std::shared_ptr<Job>;

    std::optional<Refusal>
    plan(const Session& session, const nlohmann::json& media, Job& job, bool create) const;
    nlohmann::json shown(const Session& session) const;
    nlohmann::json shown_media(const Media& media, const Session& session, bool with_mf) const;
    void run(const JobRef& job);     // asks the DCSF
    void advance(const JobRef& job); // the next phone
    void outcome(const JobRef& job, const Calls::Outcome& what);
    bool connect(Media& media, std::size_t leg, const Calls::Outcome& what, const std::string& id);
    void finish(const JobRef& job);
    void drop(const Media& media);
    void tell(const std::string& event,
              const Session& session,
              const nlohmann::json& media,
              const std::string& id,
              const std::string& failure);
    void post(std::function<void()> job);

    Calls& calls_;
    Needs needs_;
    std::size_t most_;
    mutable std::mutex mutex_; // never held while anybody else is called
    std::map<std::string, Session> sessions_;
    std::map<std::string, JobRef> asked_; // those that wait for the DCSF
    std::vector<std::pair<Clock::time_point, std::function<void()>>> delayed_;
};

} // namespace imsas
