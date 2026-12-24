#pragma once

#include "sbi_core/tls_config.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// ADR-0875: certificates and keys change while an NF runs. Whoever uses such a file asks here, and
// gets the new content within a second of the change; no restart, no signal.

namespace sbi_core {

// Tells when one of some files is not the one it was: another inode, size or modification time.
// Looks at most once a second. Not thread-safe: the owner's lock guards it.
class FileWatch {
public:
    explicit FileWatch(std::vector<std::string> paths);
    bool changed(); // true once for each change

private:
    std::string look() const;
    std::vector<std::string> paths_;
    std::string seen_;
    std::chrono::steady_clock::time_point next_look_;
};

std::string read_text_file(const std::string& path); // throws std::runtime_error

namespace http2 {

// The files of a TlsConfig as they were at one moment (PEM).
struct TlsMaterial {
    std::string cert;
    std::string key;
    std::string ca;
    std::string crl;              // empty = no revocation check
    std::string crl_path;         // of the file `crl` came from
    std::uint64_t generation = 0; // 1 for the first
};

// The revocation list every TLS connection of the process checks its peer against (setting
// `tls_crl_path`, handed over by nf_config::load as SBI_TLS_CRL_PATH). Empty = none. TS 33.310
// 5.2.2.2: a peer whose certificate is revoked is refused; a check that cannot be made, for example
// with a list that is out of date, is an error too.
std::string tls_crl_path();

// Thread-safe.
class TlsFiles {
public:
    explicit TlsFiles(const TlsConfig& tls);

    // The newest usable set. A set in which the key is not the certificate's, or a file does not
    // parse, is not used: the one before it stays (a rotation writes several files, one by one).
    // nullptr when there has been no usable set yet; error() then says why.
    std::shared_ptr<const TlsMaterial> current();
    std::string error() const;

private:
    void load(); // under mutex_
    void warn_before_expiry();

    std::string cert_path_, key_path_, ca_path_, crl_path_;
    mutable std::mutex mutex_;
    FileWatch watch_;
    std::shared_ptr<const TlsMaterial> material_;
    std::string error_;
    std::chrono::system_clock::time_point expires_;
    std::chrono::steady_clock::time_point next_warning_;
};

} // namespace http2
} // namespace sbi_core
