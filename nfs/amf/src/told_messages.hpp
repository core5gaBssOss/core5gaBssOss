#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <NGAP-PDU.h>
}

namespace sbi_core {
class ToldParameters;
}

namespace amf {

// ADR-1046: what the setting `told_parameters` wants of the NGAP messages of one gNB, in both
// directions, is told to the CHF. A rule about the UE waits until the AMF knows who it is: the
// first message of a UE comes before that.
//
// ADR-1050: so are the NAS messages in them. A ciphered one is read by nas_codec, which knows
// nothing of the UE here, so the two halves meet by the bytes on the wire: opened() and message().
class ToldMessages {
public:
    using Told = std::function<std::shared_ptr<const sbi_core::ToldParameters>()>;

    // One UE on this association. Held by the work on its messages, so that a RAN-UE-NGAP-ID that
    // is given to the next UE never brings a value to the one before.
    struct Ue {
        std::mutex mutex;
        std::string supi;
        struct Waiting {
            const char* protocol;
            std::string name;
            nlohmann::json content;
        };
        std::vector<Waiting> waiting;
    };

    explicit ToldMessages(Told told) : told_(std::move(told)) {}

    std::shared_ptr<Ue> starts(std::uint32_t ran_ue_id); // a new UE has this ID now
    std::shared_ptr<Ue> of(std::uint32_t ran_ue_id);
    void ends(std::uint32_t ran_ue_id);

    void message(const NGAP_PDU_t& pdu);
    void message(const std::vector<std::uint8_t>& bytes); // one that is sent; never throws
    void is(Ue& ue, const std::string& supi) const;       // and tells what waited for it

    // What was in a ciphered NAS message, of any gNB; never throws.
    static void opened(const Told& told,
                       const std::vector<std::uint8_t>& pdu,
                       const std::vector<std::uint8_t>& plain);

private:
    const Told told_;
    std::mutex mutex_;
    std::map<std::uint32_t, std::shared_ptr<Ue>> ues_;
};

} // namespace amf
