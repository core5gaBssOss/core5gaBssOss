#include "sbi_core/tls_material.hpp"

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <spdlog/spdlog.h>

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>

namespace sbi_core {

FileWatch::FileWatch(std::vector<std::string> paths) : paths_(std::move(paths)), seen_(look()) {
    next_look_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
}

bool FileWatch::changed() {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_look_) {
        return false;
    }
    next_look_ = now + std::chrono::seconds(1);
    auto found = look();
    if (found == seen_) {
        return false;
    }
    seen_ = std::move(found);
    return true;
}

std::string FileWatch::look() const {
    std::string out;
    for (const auto& path : paths_) {
        struct stat s {};
        if (::stat(path.c_str(), &s) == 0) {
            out += std::to_string(s.st_ino) + ':' + std::to_string(s.st_size) + ':' +
                   std::to_string(s.st_mtim.tv_sec) + '.' + std::to_string(s.st_mtim.tv_nsec);
        }
        out += ';';
    }
    return out;
}

std::string read_text_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open " + path);
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

namespace http2 {

namespace {

using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
using Cert = std::unique_ptr<X509, decltype(&X509_free)>;
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Crl = std::unique_ptr<X509_CRL, decltype(&X509_CRL_free)>;

Bio memory(const std::string& pem) {
    return {BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())), &BIO_free};
}

Cert first_certificate(const std::string& pem, const std::string& path) {
    Cert cert(PEM_read_bio_X509(memory(pem).get(), nullptr, nullptr, nullptr), &X509_free);
    if (!cert) {
        ERR_clear_error();
        throw std::runtime_error("no certificate in " + path);
    }
    return cert;
}

} // namespace

std::string tls_crl_path() {
    const char* path = std::getenv("SBI_TLS_CRL_PATH");
    return path != nullptr ? path : "";
}

TlsFiles::TlsFiles(const TlsConfig& tls)
    : cert_path_(tls.cert_path), key_path_(tls.key_path), ca_path_(tls.ca_path),
      crl_path_(tls_crl_path()), watch_({cert_path_, key_path_, ca_path_, crl_path_}) {
    load();
}

std::shared_ptr<const TlsMaterial> TlsFiles::current() {
    const std::lock_guard lock(mutex_);
    if (watch_.changed()) {
        load();
    }
    warn_before_expiry();
    return material_;
}

std::string TlsFiles::error() const {
    const std::lock_guard lock(mutex_);
    return error_;
}

void TlsFiles::load() {
    try {
        auto next = std::make_shared<TlsMaterial>();
        next->cert = read_text_file(cert_path_);
        next->key = read_text_file(key_path_);
        next->ca = read_text_file(ca_path_);
        const auto cert = first_certificate(next->cert, cert_path_);
        first_certificate(next->ca, ca_path_);
        const Key key(PEM_read_bio_PrivateKey(memory(next->key).get(), nullptr, nullptr, nullptr),
                      &EVP_PKEY_free);
        if (!key || X509_check_private_key(cert.get(), key.get()) != 1) {
            ERR_clear_error();
            throw std::runtime_error(key_path_ + " is not the key of " + cert_path_);
        }
        if (!crl_path_.empty()) {
            next->crl = read_text_file(crl_path_);
            next->crl_path = crl_path_;
            const Crl crl(PEM_read_bio_X509_CRL(memory(next->crl).get(), nullptr, nullptr, nullptr),
                          &X509_CRL_free);
            if (!crl) {
                ERR_clear_error();
                throw std::runtime_error("no revocation list in " + crl_path_);
            }
        }
        std::tm expires{};
        ASN1_TIME_to_tm(X509_get0_notAfter(cert.get()), &expires);
        expires_ = std::chrono::system_clock::from_time_t(::timegm(&expires));
        next->generation = material_ ? material_->generation + 1 : 1;
        if (material_) {
            spdlog::info("sbi-core: TLS files changed, using the new ones ({})", cert_path_);
        }
        material_ = std::move(next);
        error_.clear();
        next_warning_ = {};
    } catch (const std::exception& e) {
        error_ = e.what();
        if (material_) {
            spdlog::warn("sbi-core: the changed TLS files are not usable ({}); the earlier ones "
                         "stay in use",
                         error_);
        }
    }
}

void TlsFiles::warn_before_expiry() {
    const auto now = std::chrono::steady_clock::now();
    if (!material_ || now < next_warning_) {
        return;
    }
    next_warning_ = now + std::chrono::hours(1);
    const auto left = expires_ - std::chrono::system_clock::now();
    if (left < std::chrono::days(30)) {
        spdlog::warn("sbi-core: the certificate {} {} ({} days)",
                     cert_path_,
                     left.count() < 0 ? "HAS EXPIRED" : "expires soon",
                     std::chrono::duration_cast<std::chrono::days>(left).count());
    }
}

} // namespace http2
} // namespace sbi_core
