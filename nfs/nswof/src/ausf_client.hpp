#pragma once

#include "sbi_core/http2_client.hpp"

#include <chrono>
#include <string>

#include "logins.hpp"

namespace nswof {

// What an answer of the AUSF other than the expected one means for the login.
Ausf::Error error_of(int status, const std::string& body);

// N60: Nausf_UEAuthentication (TS29509_Nausf_UEAuthentication.yaml) with the NSWO indicator.
class SbiAusf : public Ausf {
public:
    SbiAusf(std::string base,
            std::chrono::milliseconds timeout,
            const sbi_core::http2::TlsConfig& tls);

    tl::expected<Step, Error> begin(const std::string& suci) override;
    tl::expected<Step, Error> go_on(const std::string& session, const Bytes& eap) override;

private:
    tl::expected<std::string, Error>
    post(const std::string& url, const std::string& body, int expected);

    const std::string base_;
    sbi_core::http2::Client client_;
};

} // namespace nswof
