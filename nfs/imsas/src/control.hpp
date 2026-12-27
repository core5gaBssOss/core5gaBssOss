#pragma once

// ADR-0925: a call opens data channels only when the DCSF consents. TS 23.228 V19.8.0 AC.4 and
// AC.7.1: the IMS AS tells the DCSF of an offer with data channels (Nimsas_SessionEventControl
// Notify), the DCSF may give instructions before it answers (Nimsas_MediaControl), and the call
// goes on, without the data channels that were not allowed. TS 29.175 V19.7.0 5.2 and 5.3.
//
// Fail closed: no DCSF, no answer in time or an error, and the call goes on without data channels.
//
// DISCLOSED: only offers are reported, as SESSION_ESTABLISHMENT_REQUEST and MEDIA_CHANGE_REQUEST;
// the other events are not sent. The one instruction carried out is REJECT_MEDIA: the others need
// a media function, which is not built. An offer that is in a response is not asked about and
// loses its data channels. A message with SCTP media in a multipart body is refused with 415.

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <resip/stack/SipMessage.hxx>
#include <set>
#include <string>

#include "calls.hpp"
#include "events.hpp"

namespace imsas {

class Control {
public:
    using Message = Sip::Message;
    // Sends a SessionEventNotification for this user to the DCSF and waits; true: it was taken.
    using Ask = std::function<bool(const std::string& user, const nlohmann::json& notification)>;
    // Runs a job on another thread; false: there is no room.
    using Later = std::function<bool(std::function<void()>)>;

    Control(Calls& calls, Sip& sip, Ask ask, Later later);

    void request(Message message); // from the S-CSCF, but no REGISTER

    // MediaInstructionData for a call whose offer waits for the DCSF.
    std::optional<Refusal> instruct(const std::string& session, const nlohmann::json& data);

private:
    struct Waiting {
        std::shared_ptr<resip::SipMessage> request;
        std::set<std::size_t> asked;   // media descriptions of the offer
        std::set<std::size_t> refused; // of all, those not allowed
    };

    bool cancel(const resip::SipMessage& message);
    void offer(Message message, const std::string& sdp);
    void decide(const std::string& session,
                const std::string& transaction,
                const std::string& user,
                const nlohmann::json& notification);

    Calls& calls_;
    Sip& sip_;
    Ask ask_;
    Later later_;
    std::mutex mutex_;                       // before the one of Calls
    std::map<std::string, Waiting> waiting_; // by session: one offer at a time
};

} // namespace imsas
