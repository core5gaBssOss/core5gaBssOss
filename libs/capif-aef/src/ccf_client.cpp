#include "capif_aef/ccf_client.hpp"

#include <fcntl.h>
#include <openssl/bio.h>
#include <openssl/ec.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <spdlog/spdlog.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <utility>

namespace capif {

namespace {

namespace http2 = sbi_core::http2;
using nlohmann::json;

constexpr const char* kRegistrations = "/api-provider-management/v1/registrations";

// ApiProviderFuncRole of TS 29.222 table 8.9.4.3.3-1.
constexpr std::array<std::pair<Role, const char*>, 3> kRoles{
    {{Role::Management, "AMF"}, {Role::Publishing, "APF"}, {Role::Exposing, "AEF"}}};

const char* name_of(Role role) {
    for (const auto& [r, name] : kRoles) {
        if (r == role) {
            return name;
        }
    }
    return "";
}

struct Free {
    void operator()(EVP_PKEY* p) const { EVP_PKEY_free(p); }
    void operator()(BIO* p) const { BIO_free(p); }
    void operator()(X509* p) const { X509_free(p); }
};
using Key = std::unique_ptr<EVP_PKEY, Free>;
using Bio = std::unique_ptr<BIO, Free>;
using Cert = std::unique_ptr<X509, Free>;

std::string text_of(BIO* bio) {
    char* data = nullptr;
    const auto n = BIO_get_mem_data(bio, &data);
    return n > 0 ? std::string(data, static_cast<std::size_t>(n)) : std::string{};
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string public_key_of(const std::string& private_pem) {
    const Bio in(BIO_new_mem_buf(private_pem.data(), static_cast<int>(private_pem.size())));
    const Key key(PEM_read_bio_PrivateKey(in.get(), nullptr, nullptr, nullptr));
    const Bio out(BIO_new(BIO_s_mem()));
    if (!key || PEM_write_bio_PUBKEY(out.get(), key.get()) != 1) {
        return {};
    }
    return text_of(out.get());
}

// Is less than a third of the certificate's time left, or is it not one?
bool wears_out(const std::string& pem) {
    const Bio in(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    const Cert cert(PEM_read_bio_X509(in.get(), nullptr, nullptr, nullptr));
    int days = 0;
    int seconds = 0;
    if (!cert || ASN1_TIME_diff(&days,
                                &seconds,
                                X509_get0_notBefore(cert.get()),
                                X509_get0_notAfter(cert.get())) != 1) {
        return true;
    }
    const auto whole = (static_cast<long>(days) * 86400L) + seconds;
    if (ASN1_TIME_diff(&days, &seconds, nullptr, X509_get0_notAfter(cert.get())) != 1) {
        return true;
    }
    return (static_cast<long>(days) * 86400L) + seconds < whole / 3;
}

std::string why(const ProviderDomain::Answer& answer) {
    return answer ? "status " + std::to_string(answer->status) + " " + answer->body.substr(0, 300)
                  : answer.error();
}

} // namespace

tl::expected<void, std::string> write_private(const std::filesystem::path& path,
                                              const std::string& text) {
    auto part = path;
    part += ".new";
    const int fd = ::open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return tl::unexpected(part.string() + ": " + std::strerror(errno));
    }
    std::size_t done = 0;
    while (done < text.size()) {
        const auto n = ::write(fd, text.data() + done, text.size() - done);
        if (n <= 0) {
            break;
        }
        done += static_cast<std::size_t>(n);
    }
    const bool good = done == text.size() && ::fsync(fd) == 0;
    const std::string error = std::strerror(errno);
    ::close(fd);
    std::error_code ec;
    if (good) {
        std::filesystem::rename(part, path, ec);
    }
    if (!good || ec) {
        return tl::unexpected(path.string() + ": " + (good ? ec.message() : error));
    }
    return {};
}

ProviderDomain::ProviderDomain(std::string ccf_base_url,
                               std::string credential_file,
                               std::filesystem::path state_dir,
                               std::string name,
                               http2::TlsConfig nf_tls)
    : base_(std::move(ccf_base_url)), credential_file_(std::move(credential_file)),
      state_dir_(std::move(state_dir)), name_(std::move(name)), nf_tls_(std::move(nf_tls)) {
    domain_ = json::parse(read_file(state_dir_ / "domain.json"), nullptr, false);
    if (domain_.is_object()) {
        use();
    } else {
        domain_ = nullptr;
    }
}

std::filesystem::path ProviderDomain::file(Role role, const char* suffix) const {
    return state_dir_ / (std::string(name_of(role)) + suffix);
}

std::string ProviderDomain::id(Role role) const {
    const std::lock_guard lock(mutex_);
    const auto f = functions_.find(role);
    return f == functions_.end() ? std::string{} : f->second.id;
}

ProviderDomain::Answer ProviderDomain::send(Role role,
                                            const std::string& method,
                                            const std::string& path,
                                            const json& body) const {
    std::shared_ptr<http2::Client> client;
    {
        const std::lock_guard lock(mutex_);
        const auto f = functions_.find(role);
        if (f == functions_.end()) {
            return tl::unexpected(std::string("not registered at the CAPIF core function yet"));
        }
        client = f->second.client;
    }
    http2::ClientRequest req;
    req.method = method;
    req.url = base_ + path;
    if (!body.is_null()) {
        req.headers.emplace("content-type", "application/json");
        req.body = body.dump();
    }
    return client->send(req);
}

tl::expected<void, std::string> ProviderDomain::make_keys(const char* key_suffix) const {
    std::error_code ec;
    std::filesystem::create_directories(state_dir_, ec);
    if (ec) {
        return tl::unexpected(state_dir_.string() + ": " + ec.message());
    }
    for (const auto& [role, name] : kRoles) {
        const Key key(EVP_EC_gen("P-256"));
        const Bio out(BIO_new(BIO_s_mem()));
        if (!key || PEM_write_bio_PrivateKey(
                        out.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
            return tl::unexpected(std::string("a new key cannot be made"));
        }
        if (auto done = write_private(file(role, key_suffix), text_of(out.get())); !done) {
            return done;
        }
    }
    return {};
}

json ProviderDomain::functions(const char* key_suffix) const {
    auto out = json::array();
    for (const auto& [role, name] : kRoles) {
        json f{{"regInfo", {{"apiProvPubKey", public_key_of(read_file(file(role, key_suffix)))}}},
               {"apiProvFuncRole", name},
               {"apiProvFuncInfo", name_}};
        if (const auto known = id(role); !known.empty()) {
            f["apiProvFuncId"] = known;
        }
        out.push_back(std::move(f));
    }
    return out;
}

// The registration as the CAPIF core function answered it: the certificates to their files.
tl::expected<void, std::string> ProviderDomain::take(const json& domain) {
    json kept{{"apiProvDomId", domain.at("apiProvDomId")}, {"apiProvFuncs", json::array()}};
    for (const auto& [role, name] : kRoles) {
        bool found = false;
        for (const auto& f : domain.at("apiProvFuncs")) {
            if (f.value("apiProvFuncRole", "") != name) {
                continue;
            }
            const auto cert = f.at("regInfo").value("apiProvCert", "");
            if (cert.empty()) {
                return tl::unexpected(std::string("no certificate for the ") + name);
            }
            if (auto done = write_private(file(role, ".pem"), cert); !done) {
                return done;
            }
            kept["apiProvFuncs"].push_back(
                {{"apiProvFuncId", f.at("apiProvFuncId")}, {"apiProvFuncRole", name}});
            found = true;
        }
        if (!found) {
            return tl::unexpected(std::string("the ") + name + " was not registered: " +
                                  domain.value("failReason", ""));
        }
    }
    domain_ = kept;
    if (auto done = write_private(state_dir_ / "domain.json", domain_.dump()); !done) {
        return done;
    }
    use();
    return {};
}

void ProviderDomain::use() {
    std::map<Role, Function> now;
    for (const auto& [role, name] : kRoles) {
        for (const auto& f : domain_.at("apiProvFuncs")) {
            if (f.value("apiProvFuncRole", "") != name) {
                continue;
            }
            auto client = std::make_shared<http2::Client>(
                http2::TlsConfig{.cert_path = file(role, ".pem").string(),
                                 .key_path = file(role, ".key").string(),
                                 .ca_path = nf_tls_.ca_path,
                                 .verify = {}});
            client->set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
            // Its certificate is its credential: no token of the NRF goes to the CAPIF core
            // function, which may be another operator's.
            client->set_token_source([](const std::string&) { return std::nullopt; });
            now[role] = {f.at("apiProvFuncId").get<std::string>(), std::move(client)};
        }
    }
    const std::lock_guard lock(mutex_);
    functions_ = std::move(now);
}

void ProviderDomain::forget() {
    std::error_code ec;
    std::filesystem::remove(state_dir_ / "domain.json", ec);
    domain_ = nullptr;
    const std::lock_guard lock(mutex_);
    functions_.clear();
}

tl::expected<void, std::string> ProviderDomain::ensure() {
    try {
        if (!domain_.is_null()) {
            return wears_out(read_file(file(Role::Exposing, ".pem"))) ? renew()
                                                                      : tl::expected<void, std::string>{};
        }
        auto credential = read_file(credential_file_);
        while (!credential.empty() && std::isspace(static_cast<unsigned char>(credential.back())) != 0) {
            credential.pop_back();
        }
        if (credential.empty()) {
            return tl::unexpected("no registration credential in " + credential_file_);
        }
        if (auto done = make_keys(".key"); !done) {
            return done;
        }
        http2::Client client(nf_tls_);
        client.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(10));
        client.set_token_source([](const std::string&) { return std::nullopt; });
        http2::ClientRequest req;
        req.method = "POST";
        req.url = base_ + kRegistrations;
        req.headers.emplace("content-type", "application/json");
        req.body = json{{"regSec", credential},
                        {"apiProvFuncs", functions(".key")},
                        {"apiProvDomInfo", name_}}
                       .dump();
        const auto answer = client.send(req);
        if (!answer || answer->status != 201) {
            return tl::unexpected("the registration failed: " + why(answer));
        }
        return take(json::parse(answer->body));
    } catch (const std::exception& e) {
        return tl::unexpected(std::string("the registration failed: ") + e.what());
    }
}

// New keys and with them new certificates, by the management function (TS 23.222 8.29).
tl::expected<void, std::string> ProviderDomain::renew() {
    if (auto done = make_keys(".next"); !done) {
        return done;
    }
    const auto path = std::string(kRegistrations) + "/" + domain_.at("apiProvDomId").get<std::string>();
    auto credential = read_file(credential_file_);
    while (!credential.empty() && std::isspace(static_cast<unsigned char>(credential.back())) != 0) {
        credential.pop_back();
    }
    const auto answer = send(Role::Management,
                             "PUT",
                             path,
                             json{{"apiProvDomId", domain_.at("apiProvDomId")},
                                  {"regSec", credential},
                                  {"apiProvFuncs", functions(".next")},
                                  {"apiProvDomInfo", name_}});
    if (!answer || answer->status != 200) {
        return tl::unexpected("the renewal of the certificates failed: " + why(answer));
    }
    for (const auto& [role, name] : kRoles) {
        std::error_code ec;
        std::filesystem::rename(file(role, ".next"), file(role, ".key"), ec);
        if (ec) {
            forget(); // half of it is new: register anew
            return tl::unexpected("the renewed keys cannot be kept: " + ec.message());
        }
    }
    spdlog::info("capif: the certificates of the API provider domain are renewed");
    return take(json::parse(answer->body));
}

} // namespace capif
