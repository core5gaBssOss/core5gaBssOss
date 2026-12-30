#pragma once

#include "sbi_core/http2_client.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tl/expected.hpp>

// The API provider domain of an NF at the CAPIF core function (TS 23.222 8.28 to 8.30): one API
// management, one API publishing and one API exposing function, each with a key made here and a
// certificate the CAPIF core function issued. They are kept in a directory of the NF, so that it
// is the same API provider domain after a restart.
namespace capif {

enum class Role : std::uint8_t { Management, Publishing, Exposing };

class ProviderDomain {
public:
    using Answer = tl::expected<sbi_core::http2::ClientResponse, std::string>;

    // `nf_tls` is the NF's own certificate, for the registration; `credential_file` holds the
    // "regSec" that the operator of the CAPIF core function gave.
    ProviderDomain(std::string ccf_base_url,
                   std::string credential_file,
                   std::filesystem::path state_dir,
                   std::string name,
                   sbi_core::http2::TlsConfig nf_tls);

    // Registers unless that is done. Renews the certificates when a third of their time is left.
    tl::expected<void, std::string> ensure();
    // Registers anew the next time: the CAPIF core function does not know this domain any more.
    void forget();

    [[nodiscard]] std::string id(Role role) const; // empty before the registration
    // A request to {ccf_base_url}{path} by the function of that role.
    Answer send(Role role,
                const std::string& method,
                const std::string& path,
                const nlohmann::json& body = nullptr) const;

    [[nodiscard]] const std::filesystem::path& state_dir() const { return state_dir_; }

private:
    struct Function {
        std::string id;
        std::shared_ptr<sbi_core::http2::Client> client;
    };
    [[nodiscard]] std::filesystem::path file(Role role, const char* suffix) const;
    [[nodiscard]] nlohmann::json functions(const char* key_suffix) const;
    tl::expected<void, std::string> make_keys(const char* key_suffix) const;
    tl::expected<void, std::string> take(const nlohmann::json& domain);
    tl::expected<void, std::string> renew();
    void use();

    const std::string base_;
    const std::string credential_file_;
    const std::filesystem::path state_dir_;
    const std::string name_;
    const sbi_core::http2::TlsConfig nf_tls_;
    nlohmann::json domain_; // APIProviderEnrolmentDetails without its secrets
    mutable std::mutex mutex_;
    std::map<Role, Function> functions_;
};

// Writes `text` so that a reader sees the old or the new file, for the owner's eyes only.
tl::expected<void, std::string> write_private(const std::filesystem::path& path,
                                              const std::string& text);

} // namespace capif
