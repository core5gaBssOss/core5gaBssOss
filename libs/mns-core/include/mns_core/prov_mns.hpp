// The Provisioning MnS (TS28532_ProvMnS.yaml V19.2.0, TS 32.158) for the managed objects of one
// producer, and a client for it (ADR-0935).
//
// Not here: the filter, fields and dataNodeSelector of a GET (Jex, TS 32.161), and the two 3GPP
// patch formats, which change several objects at once.
#pragma once

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

namespace mns {

// "v" and the first field of the YAML's version (TS 32.158 4.6.2).
constexpr const char* kProvRoot = "/ProvMnS/v19";

// ErrorResponseDefault. The types and reasons are those of TS 32.158 6.6.4 to 6.6.6.
struct Problem {
    int status = 400;
    std::string type = "VALIDATION_ERROR";
    std::string reason;
    std::string title;
    std::vector<std::string> bad_attributes = {};

    bool operator==(const Problem&) const = default;
};
template <typename T> using Result = tl::expected<T, Problem>;

Problem invalid_value(const std::string& attribute, const std::string& why);
Problem missing_value(const std::string& attribute);
Problem not_allowed(const char* reason, const std::string& why);
sbi_core::http2::Response problem_response(const Problem& problem);

// The managed objects of a producer. Called from several threads at once, but never two of
// create(), change() and remove().
class Objects {
public:
    virtual ~Objects() = default;

    virtual std::optional<nlohmann::json> attributes(const std::string& dn) = 0;
    virtual std::vector<std::string> below(const std::string& dn) = 0; // all levels, sorted
    // The attributes a consumer may write; nullopt for a class that is not here.
    virtual std::optional<std::set<std::string>> writable(const std::string& object_class) = 0;
    // Without `id` the producer gives one. Returns the DN.
    virtual Result<std::string> create(const std::string& parent,
                                       const std::string& object_class,
                                       const std::optional<std::string>& id,
                                       const nlohmann::json& attributes) = 0;
    // `attributes`: all of them, after the change. Only writable ones differ.
    virtual Result<void> change(const std::string& dn, const nlohmann::json& attributes) = 0;
    virtual Result<void> remove(const std::string& dn) = 0;
};

// {id, objectClass, objectInstance, attributes}
nlohmann::json representation(const std::string& dn, const nlohmann::json& attributes);

// TS 33.501 15.4, option 2: who may come is local policy, by the name in the client certificate.
bool is_manager(const sbi_core::http2::Request& request, const std::set<std::string>& managers);
sbi_core::http2::Response no_manager_response(const sbi_core::http2::Request& request);

// Adds the routes of kProvRoot. `self_base` is for the Location header. `objects` has to outlive
// the server's last request.
void add_prov_routes(sbi_core::http2::Server& server,
                     Objects& objects,
                     std::set<std::string> managers,
                     std::string self_base);

using Send = std::function<tl::expected<sbi_core::http2::ClientResponse, std::string>(
    const sbi_core::http2::ClientRequest&)>;

// A consumer. An error with status 0 means that there was no answer.
class ProvClient {
public:
    ProvClient(std::string mns_root, Send send)
        : root_(std::move(mns_root)), send_(std::move(send)) {}

    Result<nlohmann::json> get(const std::string& dn) const; // the attributes
    // The writable attributes in full; creates the object if it is not there.
    Result<nlohmann::json> put(const std::string& dn, const nlohmann::json& attributes) const;
    Result<void> patch(const std::string& dn, const nlohmann::json& attributes) const; // RFC 7396
    Result<void> remove(const std::string& dn) const; // one that is not there is fine

private:
    Result<nlohmann::json> call(const char* method,
                                const std::string& dn,
                                const std::string& type,
                                const std::string& body) const;

    std::string root_;
    Send send_;
};

} // namespace mns
