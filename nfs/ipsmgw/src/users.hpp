#pragma once

// Who is in the IMS now, for SMS (TS 24.341 V19.0.0 5.3.3.2): a third-party REGISTER of the S-CSCF
// names one public identity, the HSS has the rest (Nhss_imsSDM), and the UDM hears that this
// IP-SM-GW serves the user (Nudm_UECM, IpSmGwRegistration).

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <resip/stack/Uri.hxx>
#include <string>
#include <vector>

#include "sms_routing/sms_routing.hpp"

namespace ipsmgw {

struct User {
    std::string supi;
    std::string impu;               // as the S-CSCF registered it
    std::vector<std::string> impus; // all of the same registration
    resip::Uri scscf;
};

class Users {
public:
    struct Settings {
        std::string hss_base;
        std::string udm_base;
        std::string instance_id;
        std::string ipv4;
        std::size_t most = 100'000;
    };
    Users(Settings settings, sms_routing::Send send)
        : settings_(std::move(settings)), send_(std::move(send)) {}

    // Both wait for the HSS and the UDM. False: the user gets no SMS in the IMS.
    bool registered(const std::string& impu, const resip::Uri& scscf);
    bool left(const std::string& impu);

    // By the number of a tel URI ("msisdn-...") or by SUPI.
    std::optional<User> find(const std::string& gpsi, const std::string& supi) const;
    std::size_t size() const;

private:
    nlohmann::json ask_hss(const std::string& impu, const std::string& what);
    bool tell_udm(const std::string& supi, bool here);

    Settings settings_;
    sms_routing::Send send_;
    mutable std::mutex mutex_;
    std::map<std::string, User> by_supi_;
    std::map<std::string, std::string> supi_of_; // GPSI or public identity
    std::mutex order_;                           // one REGISTER after the other
};

} // namespace ipsmgw
