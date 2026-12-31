#include "nf_config/node_agent.hpp"

#include <curl/curl.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "nf_config/databases.hpp"
#include "nf_config/live_settings.hpp"
#include "nf_config/nf_config.hpp"

namespace nf_config {

using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr auto kReportEvery = 10s;
constexpr auto kWaitForService = 60s;
constexpr std::size_t kMostAnswer = 16U << 20U;

struct Answer {
    long status = 0; // 0: none
    json body;
    std::string error;
};

// One thread for the whole run of the program. It is stopped and joined at exit, before what it
// uses (OpenSSL among others) is destroyed.
class Agent {
public:
    static Agent& instance() {
        static Agent* const agent = new Agent; // never destroyed: stop() ends its thread
        return *agent;
    }

    void prepare(const std::string& base,
                 const std::string& certs,
                 const std::string& service,
                 const std::string& name) {
        std::array<char, 256> host{};
        ::gethostname(host.data(), host.size() - 1);
        instance_ = std::string(host.data()) + "-" + std::to_string(::getpid());
        host_ = host.data();
        std::istringstream list(base);
        for (std::string one; std::getline(list, one, ',');) {
            while (one.ends_with('/')) {
                one.pop_back();
            }
            if (!one.empty()) {
                urls_.push_back(one + "/node-config/v1/nodes/" + name);
            }
        }
        ca_ = certs + "/ca/ca.crt";
        cert_ = certs + "/" + service + "/cert.pem";
        key_ = certs + "/" + service + "/key.pem";
        ::curl_global_init(CURL_GLOBAL_DEFAULT);
        curl_.reset(::curl_easy_init());
    }

    // Asks the instances of the service in turn, the one that answered last first.
    Answer post(const char* what, json body) {
        body["instance"] = instance_;
        body["host"] = host_;
        Answer out;
        for (std::size_t i = 0; i < urls_.size(); ++i) {
            out = post_to(urls_[at_] + "/" + what, body);
            if (out.status != 0 && out.status < 500) {
                break;
            }
            at_ = (at_ + 1) % urls_.size();
        }
        return out;
    }

private:
    Answer post_to(const std::string& url, const json& body) {
        Answer out;
        auto* const c = curl_.get();
        if (c == nullptr) {
            out.error = "curl_easy_init";
            return out;
        }
        const auto text = body.dump();
        std::string got;
        std::array<char, CURL_ERROR_SIZE> error{};
        ::curl_easy_reset(c); // keeps the connection
        const std::unique_ptr<curl_slist, decltype(&::curl_slist_free_all)> headers(
            ::curl_slist_append(nullptr, "content-type: application/json"), ::curl_slist_free_all);
        ::curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        ::curl_easy_setopt(c, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_2TLS);
        ::curl_easy_setopt(c, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_3));
        ::curl_easy_setopt(c, CURLOPT_CAINFO, ca_.c_str());
        ::curl_easy_setopt(c, CURLOPT_SSLCERT, cert_.c_str());
        ::curl_easy_setopt(c, CURLOPT_SSLKEY, key_.c_str());
        ::curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers.get());
        ::curl_easy_setopt(c, CURLOPT_POSTFIELDS, text.c_str());
        ::curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(text.size()));
        ::curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS, 1000L);
        ::curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, leaving_ ? 1000L : 5000L);
        ::curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        ::curl_easy_setopt(c, CURLOPT_ERRORBUFFER, error.data());
        ::curl_easy_setopt(c, CURLOPT_WRITEDATA, &got);
        ::curl_easy_setopt(
            c, CURLOPT_WRITEFUNCTION, +[](char* data, std::size_t, std::size_t n, void* to) {
                auto& all = *static_cast<std::string*>(to);
                if (all.size() + n > kMostAnswer) {
                    return std::size_t{0};
                }
                all.append(data, n);
                return n;
            });
        ::curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        ::curl_easy_setopt(c, CURLOPT_XFERINFODATA, this);
        ::curl_easy_setopt(
            c,
            CURLOPT_XFERINFOFUNCTION,
            +[](void* self, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
                const auto& agent = *static_cast<Agent*>(self);
                return agent.stopping_ && !agent.leaving_ ? 1 : 0;
            });
        if (const auto rc = ::curl_easy_perform(c); rc != CURLE_OK) {
            out.error = error[0] != '\0' ? error.data() : ::curl_easy_strerror(rc);
            return out;
        }
        ::curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out.status);
        out.body = json::parse(got, nullptr, /*allow_exceptions=*/false);
        return out;
    }

public:
    void run(std::vector<Database> databases) {
        thread_ = std::thread([this, databases = std::move(databases)] { work(databases); });
        std::atexit([] { Agent::instance().stop(); });
    }

private:
    void work(const std::vector<Database>& databases) {
        bool lost = false;
        while (!stopping_) {
            auto report = NodeFacts::instance().report();
            report.update(LiveSettings::instance().report());
            auto& list = report["databases"] = json::array();
            for (const auto& d : databases) {
                const auto ms = ask_database(d, 1s);
                list.push_back({{"setting", d.setting},
                                {"answers", ms.has_value()},
                                {"ms", ms.value_or(0.0)}});
                if (stopping_) {
                    return;
                }
            }
            const auto answer = post("report", std::move(report));
            if (stopping_) {
                return;
            }
            if ((answer.status != 200) != lost) {
                lost = !lost;
                lost ? spdlog::warn("node-config: the report was not taken: HTTP {} {}",
                                    answer.status,
                                    answer.error)
                     : spdlog::info("node-config: reports are taken again");
            }
            if (answer.status == 200 && answer.body.is_object() &&
                answer.body.value("restart", false)) {
                spdlog::warn("node-config: an operator asked for a restart -- stopping");
                ::kill(::getpid(), SIGTERM);
                return;
            }
            if (answer.status == 200 && answer.body.is_object() &&
                answer.body.contains("settings") && answer.body.at("settings").is_object()) {
                LiveSettings::instance().change_to(answer.body.at("settings"),
                                                   answer.body.value("version", 0));
                continue; // tells at once what became of it
            }
            std::unique_lock lock(mutex_);
            wake_.wait_for(lock, kReportEvery, [this] { return stopping_.load(); });
        }
    }

    void stop() {
        {
            const std::scoped_lock lock(mutex_);
            stopping_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
        leaving_ = true;
        post("stop", json::object()); // else the console shows this instance as lost
        curl_.reset();
    }

    struct Cleanup {
        void operator()(CURL* c) const { ::curl_easy_cleanup(c); }
    };
    std::unique_ptr<CURL, Cleanup> curl_;
    std::string instance_, host_, ca_, cert_, key_;
    std::vector<std::string> urls_;
    std::size_t at_ = 0;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> leaving_{false};
    std::thread thread_;
};

} // namespace

NodeFacts& NodeFacts::instance() {
    static NodeFacts* const facts = new NodeFacts; // outlives every thread
    return *facts;
}

void NodeFacts::from_environment(const std::string& setting) {
    const std::scoped_lock lock(mutex_);
    settings_.insert(setting);
}

void NodeFacts::set_central(std::set<std::string> variables) {
    const std::scoped_lock lock(mutex_);
    central_ = std::move(variables);
}

bool NodeFacts::has_central(const std::string& variable) const {
    const std::scoped_lock lock(mutex_);
    return central_.contains(variable);
}

json NodeFacts::report() const {
    const std::scoped_lock lock(mutex_);
    return {{"fromEnvironment", settings_},
            {"answers",
             {{"good", answers_[0].load()},
              {"clientErrors", answers_[1].load()},
              {"serverErrors", answers_[2].load()}}}};
}

std::string node_name(const std::string& service, const std::string& file) {
    const auto stem = std::filesystem::path(file).stem().string();
    return stem.starts_with(service + "-") ? stem : service;
}

std::string variable_of(const std::string& service, const std::string& key) {
    auto out = service + "_" + key;
    std::ranges::transform(out, out.begin(), [](unsigned char c) {
        return c == '-' ? '_' : static_cast<char>(std::toupper(c));
    });
    return out;
}

std::uint64_t raise_open_files_limit() {
    constexpr rlim_t kMost = 1U << 20U;
    rlimit limit{};
    if (::getrlimit(RLIMIT_NOFILE, &limit) != 0) {
        spdlog::warn("open files: the limit is not known: {}", std::strerror(errno));
        return 0;
    }
    if (const auto wanted = std::min(limit.rlim_max, kMost); limit.rlim_cur < wanted) {
        const auto before = limit.rlim_cur;
        limit.rlim_cur = wanted;
        if (::setrlimit(RLIMIT_NOFILE, &limit) == 0) {
            spdlog::info("open files: the limit is raised from {} to {}", before, wanted);
        } else {
            spdlog::warn("open files: the limit stays {}: {}", before, std::strerror(errno));
            limit.rlim_cur = before;
        }
    }
    return limit.rlim_cur;
}

bool is_local(const std::string& setting) {
    static constexpr std::array<std::string_view, 9> kLocal{"port",
                                                            "advertised_fqdn",
                                                            "advertised_ipv4",
                                                            "advertised_ipv6",
                                                            "bind_address",
                                                            "sbi_bind_address",
                                                            "metrics_bind_address",
                                                            "node_config_base_url",
                                                            "node_config_certs_dir"};
    return std::ranges::find(kLocal, setting) != kLocal.end();
}

json with_environment(const std::string& service, json initial) {
    for (auto& [key, value] : initial.items()) {
        const auto variable = variable_of(service, key);
        if (const auto* const env = std::getenv(variable.c_str())) {
            if (value.is_string()) {
                value = env;
            } else if (auto parsed = json::parse(env, nullptr, false); !parsed.is_discarded()) {
                value = std::move(parsed);
            } else {
                fatal("the environment variable " + variable + " does not fit its setting");
            }
        }
    }
    return initial;
}

json central_settings(const std::string& service, const std::string& file, json initial) {
    const auto* const env = std::getenv("NODE_CONFIG_BASE_URL");
    const auto base = env != nullptr ? std::string(env) : initial.value("node_config_base_url", "");
    if (base.empty()) {
        return initial;
    }
    const auto* const certs_env = std::getenv("NODE_CONFIG_CERTS_DIR");
    const auto certs =
        certs_env != nullptr ? std::string(certs_env) : initial.value("node_config_certs_dir", "");
    if (certs.empty()) {
        fatal("node-config: node_config_certs_dir is empty");
    }
    // A program may read its settings more than once (the CHF's rating does): it gets those that it
    // runs with, and the thread that reports goes on (ADR-1033).
    static std::mutex mutex;
    static std::map<std::string, json> received;
    const std::scoped_lock lock(mutex);
    if (const auto it = received.find(service); it != received.end()) {
        return it->second;
    }
    initial = with_environment(service, std::move(initial));
    auto& agent = Agent::instance();
    agent.prepare(base, certs, service, node_name(service, file));
    const auto until = std::chrono::steady_clock::now() + kWaitForService;
    while (true) {
        auto answer = agent.post("start", {{"component", service}, {"initial", initial}});
        if (answer.status == 200 && answer.body.is_object() && answer.body.contains("settings") &&
            answer.body.at("settings").is_object()) {
            spdlog::info("node-config: running with version {} of the settings",
                         answer.body.value("version", 0));
            auto settings = std::move(answer.body.at("settings"));
            std::set<std::string> variables;
            for (const auto& [key, value] : settings.items()) {
                variables.insert(variable_of(service, key));
            }
            NodeFacts::instance().set_central(std::move(variables));
            LiveSettings::instance().start(settings, answer.body.value("version", 0));
            agent.run(databases_of(settings));
            received.emplace(service, settings);
            return settings;
        }
        const bool refused = answer.status >= 400 && answer.status < 500;
        if (refused || std::chrono::steady_clock::now() > until) {
            fatal("node-config: no settings from " + base + ": HTTP " +
                  std::to_string(answer.status) + " " + answer.error);
        }
        std::this_thread::sleep_for(1s);
    }
}

} // namespace nf_config
