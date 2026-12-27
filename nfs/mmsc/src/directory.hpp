#pragma once

// Who a phone is and who a number is. MM1 has no sign-in: the network knows the phone by its IP
// address, and the BSF knows whose PDU session has that address (Nbsf_Management_Discovery,
// TS29521_Nbsf_Management.yaml; the UPF drops packets with another source address). A number is
// looked up at the UDM (Nudm_SDM GetSupiOrGpsi, TS29503_Nudm_SDM.yaml).

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <tl/expected.hpp>

#include "charging.hpp"

namespace mmsc {

class Directory {
public:
    virtual ~Directory() = default;
    // nullopt: nobody. An error: it cannot be told now.
    using Answer = tl::expected<std::optional<Subscriber>, std::string>;
    virtual Answer by_address(const std::string& ipv4) = 0;
    virtual Answer by_number(const std::string& gpsi) = 0;
};

class SbiDirectory : public Directory {
public:
    struct Config {
        std::string bsf_base_url;
        std::string udm_base_url;
        std::string dnn; // of the PDU session the phones use for MMS; "": any
        std::chrono::milliseconds timeout{3000};
    };
    SbiDirectory(Config config, sbi_core::http2::TlsConfig tls);
    Answer by_address(const std::string& ipv4) override;
    Answer by_number(const std::string& gpsi) override;

private:
    Config config_;
    sbi_core::http2::Client client_;
};

} // namespace mmsc
