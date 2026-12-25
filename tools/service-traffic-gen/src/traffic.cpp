#include "traffic.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <random>
#include <stdexcept>
#include <thread>

#include "diameter_core/dictionary.hpp"
#include "gsmssf.hpp"
#include "ro_client.hpp"

namespace service_traffic {
namespace {

using namespace std::chrono_literals;
namespace dict = diameter_core::dictionary;
using Clock = std::chrono::steady_clock;

enum class Outcome { Completed, Refused, CutShort, Failed };

void require(bool ok, const std::string& what) {
    if (!ok) {
        throw std::invalid_argument("service traffic: " + what);
    }
}

std::string imsi_digits(std::uint64_t imsi) {
    char digits[21];
    std::snprintf(digits, sizeof digits, "%015llu", static_cast<unsigned long long>(imsi));
    return digits;
}

} // namespace

Config config_of(const nlohmann::json& file) {
    Config c;
    const auto& chf = file.at("chf");
    c.chf_host = chf.at("host").get<std::string>();
    c.diameter_port = chf.at("diameter_port").get<std::uint16_t>();
    c.cap_port = chf.at("cap_port").get<std::uint16_t>();
    c.ro_connections = chf.at("ro_connections").get<std::uint32_t>();
    c.origin_realm = chf.at("origin_realm").get<std::string>();
    c.destination_realm = chf.at("destination_realm").get<std::string>();
    c.requested_seconds = chf.at("requested_seconds").get<std::uint32_t>();
    c.answer_within = std::chrono::milliseconds(chf.at("answer_timeout_ms").get<int>());
    c.calls_per_second = file.at("calls_per_second").get<double>();
    c.workers = file.at("workers").get<std::uint32_t>();
    c.seed = file.at("seed").get<std::uint64_t>();
    c.max_calls = file.value("max_calls", std::uint64_t{0});
    for (const auto& s : file.at("services")) {
        Service out;
        out.name = s.at("name").get<std::string>();
        out.protocol = s.at("protocol").get<std::string>();
        out.share = s.at("share").get<double>();
        out.rating_group = s.value("rating_group", 0U); // the CHF's own setting for SMS
        require(out.protocol == "sms" || out.rating_group > 0, out.name + ": no rating_group");
        out.access_network = s.value("access_network", "");
        const auto first = s.at("first_imsi").get<std::string>();
        require(first.size() == 15 && first.find_first_not_of("0123456789") == std::string::npos,
                out.name + ": first_imsi needs 15 digits");
        out.first_imsi = std::stoull(first);
        out.subscribers = s.at("subscribers").get<std::uint32_t>();
        out.mean_seconds = s.value("mean_seconds", out.mean_seconds);
        out.max_seconds = s.value("max_seconds", out.max_seconds);
        require(out.protocol == "ro" || out.protocol == "cap" || out.protocol == "sms",
                out.name + ": protocol is \"ro\", \"cap\" or \"sms\"");
        if (out.protocol == "sms") {
            require(out.subscribers > 1, out.name + ": SMS needs two subscribers");
            if (!c.sms) {
                c.sms = sms_config_of(file.at("sms"));
                c.delivery_wait =
                    std::chrono::seconds(file.at("sms").at("delivery_wait_seconds").get<int>());
            }
            require(out.first_imsi >= c.sms->first_imsi,
                    out.name + ": its first_imsi is before the first_imsi of \"sms\"");
        }
        require(out.share >= 0 && out.subscribers > 0 && out.mean_seconds > 0 &&
                    out.max_seconds > 0,
                out.name + ": share, subscribers and lengths must be positive");
        // maxCallPeriodDuration and the report's time are in 100 ms units, at most 86,400 s
        // (TS 29.078).
        require(out.max_seconds <= 86400, out.name + ": max_seconds is at most 86400");
        c.services.push_back(std::move(out));
    }
    double shares = 0;
    for (const auto& s : c.services) {
        shares += s.share;
    }
    require(shares > 0, "no service has a share");
    require(c.calls_per_second > 0 && c.workers > 0 && c.ro_connections > 0 &&
                c.requested_seconds > 0 && c.answer_within > 0ms,
            "calls_per_second, workers, ro_connections, requested_seconds and answer_timeout_ms "
            "must be positive");
    return c;
}

Call call_of(const Config& config, std::uint64_t n) {
    std::seed_seq mix{static_cast<std::uint32_t>(config.seed),
                      static_cast<std::uint32_t>(config.seed >> 32),
                      static_cast<std::uint32_t>(n),
                      static_cast<std::uint32_t>(n >> 32)};
    std::mt19937_64 random(mix);
    std::vector<double> shares;
    for (const auto& s : config.services) {
        shares.push_back(s.share);
    }
    Call call;
    call.service = std::discrete_distribution<std::size_t>(shares.begin(), shares.end())(random);
    const auto& service = config.services[call.service];
    const auto imsi = service.first_imsi + std::uniform_int_distribution<std::uint32_t>(
                                               0, service.subscribers - 1)(random);
    call.imsi = imsi_digits(imsi);
    const auto length = std::exponential_distribution<double>(1.0 / service.mean_seconds)(random);
    call.seconds = static_cast<std::uint32_t>(
        std::clamp(std::ceil(length), 1.0, static_cast<double>(service.max_seconds)));
    if (service.protocol == "sms") { // anyone but the sender
        const auto step =
            std::uniform_int_distribution<std::uint32_t>(1, service.subscribers - 1)(random);
        call.other_imsi = imsi_digits(service.first_imsi +
                                      (imsi - service.first_imsi + step) % service.subscribers);
    }
    return call;
}

class Generator::Worker {
public:
    Worker(Generator& owner, imsgwf::Ro& ro) : owner_(owner), ro_(ro) {}

    Outcome make(const Call& call, std::uint64_t n, Counters& counters) {
        const auto& service = owner_.config_.services[call.service];
        if (service.protocol == "ro") {
            return ims_call(service, call, n, counters);
        }
        if (service.protocol == "sms") {
            switch (owner_.sms_->send(call.imsi, call.other_imsi)) {
                case SmsPhones::Result::Accepted:
                    return Outcome::Completed;
                case SmsPhones::Result::Refused:
                    return Outcome::Refused;
                case SmsPhones::Result::Failed:
                    return Outcome::Failed;
            }
        }
        try {
            return camel_call(service, call, counters);
        } catch (const std::exception& e) {
            spdlog::warn("{}: {}, opening a new association", service.name, e.what());
            gsmssf_.reset(); // the CHF drops the dialogue with the association
            return Outcome::Failed;
        }
    }

private:
    Outcome ims_call(const Service& service, const Call& call, std::uint64_t n, Counters& count) {
        namespace type = dict::Dcc::CcRequestType;
        imsgwf::ChargingRequest r;
        r.session_id = "service-traffic." + owner_.config_.origin_realm + ";" + owner_.run_id_ +
                       ";" + std::to_string(n);
        r.imsi = call.imsi;
        r.served_user = "sip:" + call.imsi + "@" + owner_.config_.origin_realm;
        r.calling_party = r.served_user;
        r.called_party = "tel:+999700000000";
        r.icid = r.session_id;
        r.access_network = service.access_network;
        r.rating_group = service.rating_group;
        r.type = type::kInitial;
        r.requested_s = owner_.config_.requested_seconds;
        const auto ok = [](const std::optional<imsgwf::ChargingAnswer>& a) {
            return a && a->result == dict::ResultCode::kDiameterSuccess;
        };
        auto answer = ro_.charge(r);
        if (!answer) {
            return Outcome::Failed;
        }
        const bool granted = ok(answer) && answer->granted_s.value_or(0) > 0;
        std::uint32_t left = granted ? call.seconds : 0;
        std::uint32_t total = 0;
        bool cut_short = false;
        r.type = type::kUpdate;
        while (granted && left > answer->granted_s.value_or(0)) {
            const auto period = *answer->granted_s;
            left -= period;
            total += period;
            ++r.number;
            r.used_s = period;
            answer = ro_.charge(r);
            if (!answer) {
                return Outcome::Failed;
            }
            ++count.renewals;
            if (!ok(answer) || answer->granted_s.value_or(0) == 0) {
                cut_short = true;
                left = 0;
                break;
            }
        }
        // A refused session is ended too, as the IMS-GWF does.
        r.type = type::kTermination;
        ++r.number;
        r.requested_s.reset();
        r.used_s = left;
        if (!ok(ro_.charge(r))) {
            return granted ? Outcome::Failed : Outcome::Refused;
        }
        if (!granted) {
            return Outcome::Refused;
        }
        count.seconds += total + left;
        return cut_short ? Outcome::CutShort : Outcome::Completed;
    }

    Outcome camel_call(const Service& service, const Call& call, Counters& count) {
        if (!gsmssf_) {
            auto fresh = std::make_unique<GsmSsf>();
            if (!fresh->connect(owner_.config_.chf_host,
                                owner_.config_.cap_port,
                                owner_.config_.answer_within)) {
                throw std::runtime_error("the CHF did not take the association");
            }
            gsmssf_ = std::move(fresh);
        }
        gsmssf_->send_initial_dp(static_cast<std::int32_t>(service.rating_group), call.imsi);
        const auto first = gsmssf_->reply();
        if (!first || first->ended || !first->granted_s) {
            throw std::runtime_error("no ApplyCharging for the InitialDP");
        }
        const bool granted = *first->granted_s > 0;
        std::int32_t allowed = *first->granted_s; // of the whole call so far
        const auto wanted = granted ? static_cast<std::int32_t>(call.seconds) : 0;
        bool cut_short = false;
        while (wanted > allowed) {
            gsmssf_->send_report(allowed, true);
            // The CHF sends nothing when it gives no more time (cap_server.cpp), so a refusal and a
            // lost answer look the same here: the call ends with the time it had.
            std::optional<GsmSsf::Reply> more;
            try {
                more = gsmssf_->reply();
            } catch (const std::exception&) {
                more.reset();
            }
            ++count.renewals;
            if (!more || more->granted_s.value_or(0) <= 0) {
                cut_short = true;
                break;
            }
            allowed += *more->granted_s;
        }
        const auto used = std::min(wanted, allowed);
        gsmssf_->send_final_report(used);
        for (auto end = gsmssf_->reply();; end = gsmssf_->reply()) {
            if (!end) {
                throw std::runtime_error("the association closed before the call ended");
            }
            if (end->ended) {
                break;
            }
        }
        if (!granted) {
            return Outcome::Refused;
        }
        count.seconds += static_cast<std::uint64_t>(used);
        return cut_short ? Outcome::CutShort : Outcome::Completed;
    }

    Generator& owner_;
    imsgwf::Ro& ro_;
    std::unique_ptr<GsmSsf> gsmssf_;
};

Generator::Generator(Config config)
    : config_(std::move(config)),
      run_id_(std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count())) {
    for (std::size_t i = 0; i < config_.services.size(); ++i) {
        counters_.push_back(std::make_unique<Counters>());
    }
    if (config_.sms) {
        sms_ = std::make_unique<SmsPhones>(*config_.sms);
    }
}

Generator::~Generator() = default;

void Generator::run(const std::atomic<bool>& stop) {
    std::vector<std::unique_ptr<imsgwf::RoClient>> ro;
    if (std::ranges::any_of(config_.services, [](const auto& s) { return s.protocol == "ro"; })) {
        for (std::uint32_t i = 0; i < config_.ro_connections; ++i) {
            imsgwf::RoClient::Config rc;
            rc.host = config_.chf_host;
            rc.port = config_.diameter_port;
            rc.self.origin_host =
                "service-traffic-" + std::to_string(i) + "." + config_.origin_realm;
            rc.self.origin_realm = config_.origin_realm;
            rc.self.destination_realm = config_.destination_realm;
            rc.self.host_ipv4 = 0x7F000001;
            rc.answer_within = config_.answer_within;
            ro.push_back(std::make_unique<imsgwf::RoClient>(rc));
        }
    }
    struct NoRo : imsgwf::Ro {
        std::optional<imsgwf::ChargingAnswer> charge(const imsgwf::ChargingRequest&) override {
            return std::nullopt;
        }
    } none;
    if (sms_) {
        const auto first = std::ranges::find_if(config_.services,
                                                [](const auto& s) { return s.protocol == "sms"; });
        if (!sms_->wait_ready(imsi_digits(first->first_imsi), 30s)) {
            throw std::runtime_error("service traffic: the SMSF activates no phone");
        }
    }
    const auto start = Clock::now();
    {
        std::vector<std::jthread> threads;
        for (std::uint32_t w = 0; w < config_.workers; ++w) {
            imsgwf::Ro& mine = ro.empty() ? static_cast<imsgwf::Ro&>(none) : *ro[w % ro.size()];
            threads.emplace_back([this, &stop, &mine, start] {
                Worker worker(*this, mine);
                while (!stop) {
                    const auto n = next_++;
                    if (config_.max_calls != 0 && n >= config_.max_calls) {
                        return;
                    }
                    const auto due =
                        start +
                        std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(
                            static_cast<double>(n) / config_.calls_per_second));
                    while (!stop && Clock::now() < due) {
                        std::this_thread::sleep_until(std::min(due, Clock::now() + 200ms));
                    }
                    if (stop) {
                        return;
                    }
                    if (Clock::now() - due > 1s) {
                        ++late_;
                    }
                    const auto call = call_of(config_, n);
                    auto& count = *counters_[call.service];
                    ++count.attempted;
                    switch (worker.make(call, n, count)) {
                        case Outcome::Completed:
                            ++count.completed;
                            break;
                        case Outcome::CutShort:
                            ++count.cut_short;
                            break;
                        case Outcome::Refused:
                            ++count.refused;
                            break;
                        case Outcome::Failed:
                            ++count.failed;
                            break;
                    }
                }
            });
        }
    }
    if (sms_) {
        std::uint64_t accepted = 0;
        for (std::size_t i = 0; i < config_.services.size(); ++i) {
            accepted += config_.services[i].protocol == "sms" ? counters_[i]->completed.load() : 0;
        }
        const auto until = Clock::now() + config_.delivery_wait;
        while (sms_->delivered() < accepted && Clock::now() < until) {
            std::this_thread::sleep_for(100ms);
        }
    }
}

nlohmann::json Generator::report() const {
    nlohmann::json out{{"run_id", run_id_}, {"late_calls", late_.load()}};
    if (sms_) {
        out["sms_delivered"] = sms_->delivered();
    }
    for (std::size_t i = 0; i < config_.services.size(); ++i) {
        const auto& c = *counters_[i];
        out["services"][config_.services[i].name] = {{"attempted", c.attempted.load()},
                                                     {"completed", c.completed.load()},
                                                     {"cut_short", c.cut_short.load()},
                                                     {"refused", c.refused.load()},
                                                     {"failed", c.failed.load()},
                                                     {"renewals", c.renewals.load()},
                                                     {"seconds", c.seconds.load()}};
    }
    return out;
}

} // namespace service_traffic
