#pragma once

// A scripted CHF for tests of the SMF: it answers Nchf_ConvergedCharging as the test wants and
// keeps what it was asked, on the port of config/smf.json.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/http2_server.hpp"

#include <boost/asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace nf_test {

inline sbi_core::http2::TlsConfig test_tls() {
    return {.cert_path = CERTS_DIR "/hello-nf/cert.pem",
            .key_path = CERTS_DIR "/hello-nf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

class ServerThread {
public:
    explicit ServerThread(boost::asio::io_context& ioc)
        : ioc_(ioc), thread_([&ioc] { ioc.run(); }) {}
    ~ServerThread() {
        ioc_.stop();
        thread_.join();
    }
    ServerThread(const ServerThread&) = delete;
    ServerThread& operator=(const ServerThread&) = delete;

private:
    boost::asio::io_context& ioc_;
    std::thread thread_;
};

// Answers Create and every Update with what the test set.
class ScriptedChf {
public:
    explicit ScriptedChf(const nlohmann::json& create)
        : server_(ioc_, "127.0.0.1", 7784, test_tls()) {
        const std::string api = "/nchf-convergedcharging/v3/chargingdata";
        server_.add_route("POST", api, [this, create](const sbi_core::http2::Request& req) {
            {
                const std::scoped_lock lock(mutex_);
                if (out_of_order_) {
                    sbi_core::http2::Response r;
                    r.status = 503;
                    return r;
                }
                creates_.push_back(nlohmann::json::parse(req.body));
                keys_.push_back(req.headers.find("3gpp-sbi-request-info")->second);
                if (lose_answers_) {
                    sbi_core::http2::Response r;
                    r.status = 504;
                    return r;
                }
            }
            auto r = answer(req, create);
            r.status = 201;
            r.headers.emplace("location", "https://127.0.0.1:7784/chargingdata/chg-1");
            return r;
        });
        server_.add_route(
            "POST", api + "/{ref}/update", [this](const sbi_core::http2::Request& req) {
                const std::scoped_lock lock(mutex_);
                updates_.push_back(nlohmann::json::parse(req.body));
                if (out_of_order_) {
                    sbi_core::http2::Response r;
                    r.status = 503;
                    return r;
                }
                return answer(req, next_);
            });
        server_.add_route(
            "POST", api + "/{ref}/release", [this](const sbi_core::http2::Request& req) {
                const std::scoped_lock lock(mutex_);
                releases_.push_back(nlohmann::json::parse(req.body));
                keys_.push_back(req.headers.find("3gpp-sbi-request-info")->second);
                sbi_core::http2::Response r;
                r.status = lose_answers_ ? 504 : 204;
                return r;
            });
        server_.add_route("PUT",
                          "/chf-admin/v1/facts/{subject}/{fact}",
                          [this](const sbi_core::http2::Request& req) {
                              const std::scoped_lock lock(mutex_);
                              facts_[req.path_params.at("subject")][req.path_params.at("fact")] =
                                  nlohmann::json::parse(req.body).at("value");
                              sbi_core::http2::Response r;
                              r.status = 204;
                              return r;
                          });
        server_.start();
        thread_.emplace(ioc_);
    }
    void next(nlohmann::json unit_information) {
        const std::scoped_lock lock(mutex_);
        next_ = std::move(unit_information);
    }
    void out_of_order(bool yes) {
        const std::scoped_lock lock(mutex_);
        out_of_order_ = yes;
    }
    // It works on each Create and Release, and the SMF does not hear of it.
    void lose_answers(bool yes) {
        const std::scoped_lock lock(mutex_);
        lose_answers_ = yes;
    }
    // The idempotency keys of the Creates and Releases, in order.
    std::vector<std::string> keys() {
        const std::scoped_lock lock(mutex_);
        return keys_;
    }
    // What was told about a customer (ADR-1004): the last value of each fact.
    nlohmann::json facts(const std::string& subject) {
        const std::scoped_lock lock(mutex_);
        return facts_.value(subject, nlohmann::json::object());
    }
    std::vector<nlohmann::json> creates() {
        const std::scoped_lock lock(mutex_);
        return creates_;
    }
    std::vector<nlohmann::json> updates() {
        const std::scoped_lock lock(mutex_);
        return updates_;
    }
    std::vector<nlohmann::json> releases() {
        const std::scoped_lock lock(mutex_);
        return releases_;
    }

private:
    static sbi_core::http2::Response answer(const sbi_core::http2::Request& req,
                                            const nlohmann::json& information) {
        const auto body = nlohmann::json::parse(req.body);
        nlohmann::json units = nlohmann::json::array();
        for (const auto& usage : body.value("multipleUnitUsage", nlohmann::json::array())) {
            auto unit = information;
            unit["ratingGroup"] = usage.at("ratingGroup");
            units.push_back(unit);
        }
        return sbi_core::http2::Response::json(
            200,
            nlohmann::json{{"invocationTimeStamp", body.at("invocationTimeStamp")},
                           {"invocationSequenceNumber", body.at("invocationSequenceNumber")},
                           {"multipleUnitInformation", units}}
                .dump());
    }
    boost::asio::io_context ioc_;
    sbi_core::http2::Server server_;
    std::mutex mutex_;
    nlohmann::json next_ = nlohmann::json::object();
    bool out_of_order_ = false;
    bool lose_answers_ = false;
    std::vector<std::string> keys_;
    nlohmann::json facts_ = nlohmann::json::object();
    std::vector<nlohmann::json> creates_;
    std::vector<nlohmann::json> updates_;
    std::vector<nlohmann::json> releases_;
    std::optional<ServerThread> thread_;
};

} // namespace nf_test
