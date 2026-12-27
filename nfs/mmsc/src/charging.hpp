#pragma once

// What the CHF is told about a multimedia message: MMSChargingInformation of
// TS32291_Nchf_ConvergedCharging.yaml, filled as TS 32.270 V19.0.0 table 6.4.2.1 describes it.
//
// Not filled, disclosed: User Location Info, UE Time Zone and RAT Type (nothing on MM1 or in the
// BSF's binding tells them), VAS and VASP Identifier (there is no MM7).

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#include "pdu.hpp"

namespace mmsc {

struct Subscriber {
    std::string supi;
    std::string gpsi; // "msisdn-..."
    bool operator==(const Subscriber&) const = default;
};

struct Message {
    std::string id;
    Subscriber originator;
    std::vector<Subscriber> recipients;
    Pdu submission; // the M-Send.req
    std::chrono::system_clock::time_point submitted_at;
    std::chrono::system_clock::time_point available_at;
    std::chrono::system_clock::time_point expires_at;
};

// The submission of a message to all its recipients, charged to the originator.
nlohmann::json submission_charging(const Message& message, std::int64_t rating_group);

enum class Delivery { Asked, Done, NotDone };
// The retrieval by one recipient, charged to that recipient.
nlohmann::json retrieval_charging(const Message& message,
                                  const Subscriber& recipient,
                                  std::int64_t rating_group,
                                  Delivery delivery);

} // namespace mmsc
