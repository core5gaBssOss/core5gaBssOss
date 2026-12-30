#pragma once

// For the tests of the application enablers (nfs/uae ADR-0972, nfs/vae ADR-0978): the UDM that says
// where the UEs are, and the application that hears of it, scripted.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"
#include "sbi_core/nf_service.hpp"

#include <boost/asio/executor_work_guard.hpp>
#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "test_tokens.hpp"

namespace nf_test {

// UserLocation of TS29571_CommonData.yaml.
inline nlohmann::json in_cell(const std::string& cell) {
    const nlohmann::json plmn{{"mcc", "999"}, {"mnc", "70"}};
    return {{"nrLocation",
             {{"tai", {{"plmnId", plmn}, {"tac", "000001"}}},
              {"ncgi", {{"plmnId", plmn}, {"nrCellId", cell}}}}}};
}
// A degree of latitude is 111,195 m on a sphere of the mean radius.
inline const nlohmann::json kCells = nlohmann::json::array(
    {{{"nr_cell_id", "000000010"}, {"latitude", 25.000}, {"longitude", 55.0}},
     {{"nr_cell_id", "000000020"}, {"latitude", 25.009}, {"longitude", 55.0}},   // 1,001 m
     {{"nr_cell_id", "000000030"}, {"latitude", 25.090}, {"longitude", 55.0}}}); // 10,008 m

inline sbi_core::http2::TlsConfig tls_of(const char* nf) {
    return {.cert_path = std::string(CERTS_DIR) + "/" + nf + "/cert.pem",
            .key_path = std::string(CERTS_DIR) + "/" + nf + "/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// The UDM, and the application that is told.
class Peers {
public:
    Peers() : server_(ioc_, "127.0.0.1", 0, tls_of("hello-nf")) {
        server_.add_route(
            "POST",
            "/nudm-ee/v1/{ueIdentity}/ee-subscriptions",
            [this](const sbi_core::http2::Request& req) {
                const auto body = nlohmann::json::parse(req.body);
                const auto type = body.at("monitoringConfigurations").at("0").at("eventType");
                const std::lock_guard lock(mutex_);
                const auto id = "ee-" + std::to_string(++last_id_);
                followed_[id] = {req.path_params.at("ueIdentity"), type.get<std::string>()};
                callbacks_[followed_[id]] = body.at("callbackReference").get<std::string>();
                auto resp = sbi_core::http2::Response::json(201, req.body);
                resp.headers.emplace("location", req.path + "/" + id);
                return resp;
            });
        server_.add_route("DELETE",
                          "/nudm-ee/v1/{ueIdentity}/ee-subscriptions/{id}",
                          [this](const sbi_core::http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              followed_.erase(req.path_params.at("id"));
                              sbi_core::http2::Response resp;
                              resp.status = 204;
                              return resp;
                          });
        // The UDM names the GPSI of a SUPI: imsi-<n> is msisdn-<n>.
        server_.add_route(
            "GET",
            "/nudm-sdm/v2/{ueId}/id-translation-result",
            [](const sbi_core::http2::Request& req) {
                const auto supi = req.path_params.at("ueId");
                return sbi_core::http2::Response::json(
                    200,
                    nlohmann::json{{"supi", supi}, {"gpsi", "msisdn-" + supi.substr(5)}}.dump());
            });
        // The PCF: what the NEF asks it for.
        server_.add_route("POST",
                          "/npcf-policyauthorization/v1/app-sessions",
                          [this](const sbi_core::http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              told_[req.path].push_back(nlohmann::json::parse(req.body));
                              if (const auto no = answers_.find(req.path);
                                  no != answers_.end() && !no->second.is_null()) {
                                  return sbi_core::http2::Response::json(403, no->second.dump());
                              }
                              auto resp = sbi_core::http2::Response::json(201, req.body);
                              resp.headers.emplace("location",
                                                   req.path + "/" +
                                                       std::to_string(told_[req.path].size()));
                              return resp;
                          });
        server_.add_route("POST",
                          "/npcf-policyauthorization/v1/app-sessions/{id}/delete",
                          [this](const sbi_core::http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              told_["/deleted"].push_back(req.path_params.at("id"));
                              sbi_core::http2::Response resp;
                              resp.status = 204;
                              return resp;
                          });
        // The CHF hears what prices can depend on (ADR-1004): [value, since] by subject and fact.
        server_.add_route("PUT",
                          "/chf-admin/v1/facts/{subject}/{fact}",
                          [this](const sbi_core::http2::Request& req) {
                              const std::lock_guard lock(mutex_);
                              told_[req.path].push_back(nlohmann::json::parse(req.body));
                              sbi_core::http2::Response resp;
                              resp.status = 204;
                              return resp;
                          });
        for (const std::string path : {"/v2x/messages",
                                       "/v2x/reports",
                                       "/v2x/groups",
                                       "/v2x/sessions",
                                       "/v2x/pc5",
                                       "/v2x/requirements",
                                       "/v2x/control/req-qos-adapt",
                                       "/v2x/control/qos-change",
                                       "/uss/uav-status",
                                       "/near",
                                       "/uss/c2mode-mngt-completion",
                                       "/uss/inform-selec-c2mode",
                                       "/uss/inform-c2mode-switch",
                                       "/uss/daa-policy",
                                       "/uss/daa-events",
                                       "/uss/notify-comp",
                                       "/uss/notify-events",
                                       "/uss/change",
                                       "/nchf-convergedcharging/v3/chargingdata"}) {
            server_.add_route("POST", path, [this, path](const sbi_core::http2::Request& req) {
                const std::lock_guard lock(mutex_);
                told_[path].push_back(nlohmann::json::parse(req.body));
                if (const auto it = answers_.find(path); it != answers_.end()) {
                    return sbi_core::http2::Response::json(path.starts_with("/nchf-") ? 201 : 200,
                                                           it->second.dump());
                }
                sbi_core::http2::Response resp;
                resp.status = 204;
                return resp;
            });
        }
        server_.start();
        for (int i = 0; i < 4; ++i) {
            threads_.emplace_back([this] { ioc_.run(); });
        }
    }
    ~Peers() {
        guard_.reset();
        ioc_.stop();
        for (auto& t : threads_) {
            t.join();
        }
    }
    Peers(const Peers&) = delete;
    Peers& operator=(const Peers&) = delete;

    std::string base() const { return "https://127.0.0.1:" + std::to_string(server_.local_port()); }
    std::size_t followed() {
        const std::lock_guard lock(mutex_);
        return followed_.size();
    }
    std::string callback(const std::string& gpsi, const std::string& type) {
        const std::lock_guard lock(mutex_);
        return callbacks_[{gpsi, type}];
    }
    std::vector<nlohmann::json> told(const std::string& path) {
        const std::lock_guard lock(mutex_);
        return told_[path];
    }
    // The values that the CHF was told, in their order.
    nlohmann::json facts(const std::string& subject, const std::string& fact) {
        auto out = nlohmann::json::array();
        for (const auto& body : told("/chf-admin/v1/facts/" + subject + "/" + fact)) {
            out.push_back(body.at("value"));
        }
        return out;
    }
    // From now on 200 with this, not 204.
    void answer(const std::string& path, nlohmann::json body) {
        const std::lock_guard lock(mutex_);
        answers_[path] = std::move(body);
    }

private:
    std::mutex mutex_;
    int last_id_ = 0;
    std::map<std::string, std::pair<std::string, std::string>> followed_;
    std::map<std::pair<std::string, std::string>, std::string> callbacks_;
    std::map<std::string, std::vector<nlohmann::json>> told_;
    std::map<std::string, nlohmann::json> answers_;
    boost::asio::io_context ioc_;
    boost::asio::executor_work_guard<boost::asio::io_context::executor_type> guard_{
        boost::asio::make_work_guard(ioc_)};
    sbi_core::http2::Server server_;
    std::vector<std::thread> threads_;
};

// The NRF gives tokens only for a CHF that it knows; the Peers are that CHF.
inline bool register_chf() {
    sbi_core::http2::ClientRequest put;
    put.method = "PUT";
    put.url = std::string(kTestNrfBase) +
              "/nnrf-nfm/v1/nf-instances/00000000-0000-4000-8000-0000000000cf";
    put.headers.emplace("content-type", "application/json");
    put.body =
        nlohmann::json{
            {"nfInstanceId", "00000000-0000-4000-8000-0000000000cf"},
            {"nfType", "CHF"},
            {"nfStatus", "REGISTERED"},
            {"ipv4Addresses", {"127.0.0.1"}},
            {"nfServices",
             nlohmann::json::array(
                 {sbi_core::nrf::service_entry(
                      "nchf-convergedcharging", "v3", "3.2.0", "127.0.0.1", 443),
                  sbi_core::nrf::service_entry("chf-admin", "v1", "1.0.0", "127.0.0.1", 443)})}}
            .dump();
    const auto resp = test_af_client().send(put);
    return resp.has_value() && resp->status / 100 == 2;
}

inline std::string location_of(const sbi_core::http2::ClientResponse& resp) {
    const auto it = resp.headers.find("location");
    return it == resp.headers.end() ? "" : it->second;
}

} // namespace nf_test
