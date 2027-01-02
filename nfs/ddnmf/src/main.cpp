// nfs/ddnmf: the 5G Direct Discovery Name Management Function (ADR-0928), reference point N48.
// Phones that are near each other find each other without the network in between (5G ProSe); this
// NF gives them the codes to announce and to look for, checks what they heard, and charges it.
//
// Stage 2: TS 23.304 V19.6.0 4.3.2 and 6.3.1, TS 33.503 V19.3.0 5.2.3 and 6.1.3.1 (security), TS
// 23.003 V19.8.0 24.2 and 24.3 (identities). Stage 3: TS 24.554 V19.6.0 6.2.2, 6.2.4, 6.2.8
// and 10.5 (PC3a, XML over HTTP; TS 24.554 has no OpenAPI YAML) and TS 32.277 V19.2.0 5.4.2.2
// (TS32291_Nchf_ConvergedCharging.yaml, consumed). Subscribers: TS29503_Nudm_SDM.yaml (consumed).
// Keys: TS29535_Naanf_AKMA.yaml and TS29309_Nbsp_GBA.yaml (consumed). 5G_APIs commit
// bca84b60a37773133bcae97e5c6c0d10a93b47b6.
//
// DISCLOSED, not hidden: open discovery with model A in the own network only. No restricted
// discovery, no model B, no relays, no N5g-ddnmf_Discovery towards other networks' 5G DDNMF (TS
// 29.555), no country-wide or global application IDs, no wildcards, no application-controlled
// extension, no change that starts at the network (T5067, T5069). It offers no SBI service.

#include "sbi_core/advertised_address.hpp"
#include "sbi_core/http2_client.hpp"
#include "sbi_core/logging.hpp"
#include "sbi_core/metrics.hpp"
#include "sbi_core/nrf_heartbeat.hpp"
#include "sbi_core/oauth2_client.hpp"
#include "sbi_core/otel.hpp"
#include "sbi_core/uuid.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

#include "aka_crypto/hex.hpp"
#include "app_keys/key_source.hpp"
#include "app_keys/phone_listener.hpp"
#include "nf_config/nf_config.hpp"
#include "nf_config/valkey_state.hpp"
#include "service.hpp"

namespace {

using nlohmann::json;

#ifndef CERTS_DIR
#error "CERTS_DIR must be defined by CMake (see nfs/ddnmf/CMakeLists.txt)"
#endif
#ifndef CONFIG_DIR
#error "CONFIG_DIR must be defined by CMake (see nfs/ddnmf/CMakeLists.txt)"
#endif

// TS 24.109 5.3 and TS 33.535 B.1.3.2.2: what a PSK identity begins with.
constexpr const char* kAkma = "3GPP-AKMA";
constexpr const char* kGba = "3GPP-bootstrapping";

sbi_core::http2::TlsConfig ddnmf_tls() {
    return {.cert_path = CERTS_DIR "/ddnmf/cert.pem",
            .key_path = CERTS_DIR "/ddnmf/key.pem",
            .ca_path = CERTS_DIR "/ca/ca.crt",
            .verify = {}};
}

// On its own thread, joined before main() returns (ADR-0757).
void run_nrf_lifecycle(const std::stop_token& stop,
                       const std::string& instance_id,
                       const std::string& nrf_base,
                       const json& profile) {
    sbi_core::http2::Client client(ddnmf_tls());
    sbi_core::install_default_token_source(client.tls(), nrf_base + "/oauth2/token", instance_id);
    const sbi_core::nrf::Registration reg{.nrf_base = nrf_base,
                                          .nf_instance_id = instance_id,
                                          .profile = profile,
                                          .log_name = "ddnmf",
                                          .on_registered = sbi_core::clear_default_token_backoff};
    while (!sbi_core::nrf::register_instance(client, reg)) {
        spdlog::warn("ddnmf: NRF registration attempt failed, retrying");
        if (!sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(1))) {
            return;
        }
    }
    spdlog::info("ddnmf: registered with NRF");
    sbi_core::nrf::run_heartbeats(
        client, reg, std::chrono::seconds(profile.at("heartBeatTimer").get<int>() / 2), stop);
}

// One line of 64 hexadecimal digits. It seals the kept entries, and the codes of the applications
// come from it, so all instances with one state need the same.
aka_crypto::Aes256Key read_key(const std::string& path) {
    std::ifstream in(path);
    std::string text;
    in >> text;
    const auto key = aka_crypto::from_hex<32>(text);
    if (!key) {
        nf_config::fatal("ddnmf: the key " + path + " is missing or not 64 hexadecimal digits");
    }
    return *key;
}

// These throw for a value that cannot be used.
std::int64_t between(const json& from, const char* name, std::int64_t least, std::int64_t most) {
    const auto value = nf_config::require<std::int64_t>(from, name);
    if (value < least || value > most) {
        throw std::invalid_argument(std::string(name) + " must be from " + std::to_string(least) +
                                    " to " + std::to_string(most));
    }
    return value;
}

std::vector<ddnmf::Application> read_applications(const json& config, const ddnmf::Plmn& home) {
    std::vector<ddnmf::Application> out;
    for (const auto& one : nf_config::require<json>(config, "applications")) {
        ddnmf::Application app;
        const auto os_id = aka_crypto::from_hex<16>(nf_config::require<std::string>(one, "os_id"));
        app.os_app_id = nf_config::require<std::string>(one, "os_app_id");
        app.application_ids =
            nf_config::require<std::vector<std::string>>(one, "prose_application_ids");
        app.announce = nf_config::require<bool>(one, "announce");
        app.monitor = nf_config::require<bool>(one, "monitor");
        if (!os_id) {
            throw std::invalid_argument("applications: os_id must be 32 hexadecimal digits");
        }
        app.os_id = aka_crypto::to_hex(*os_id);
        for (const auto& id : app.application_ids) {
            const auto parsed = ddnmf::parse_application_id(id);
            if (!parsed || parsed->wild || parsed->scope != ddnmf::ApplicationId::Scope::Plmn ||
                parsed->plmn != home) {
                throw std::invalid_argument("applications: \"" + id +
                                            "\" is not a ProSe application ID of this network "
                                            "(mccXXX.mncYYY.ProSeApp.name)");
            }
        }
        out.push_back(std::move(app));
    }
    return out;
}

// What an operator can change while the program runs.
void read_limits(const json& config, ddnmf::Rules& rules) {
    rules.applications = read_applications(config, rules.home);
    rules.code_minutes = between(config, "announce_minutes", 1, 525'600);
    rules.filter_minutes = between(config, "monitor_minutes", 1, 525'600);
    rules.match_minutes = between(config, "match_minutes", 1, 525'600);
    rules.refresh_minutes = between(config, "match_refresh_minutes", 1, 525'600);
    rules.max_offset = static_cast<int>(between(config, "max_offset_seconds", 1, 32));
    rules.oldest_report =
        std::chrono::seconds(between(config, "match_report_max_age_seconds", 1, 86'400));
}

int run();

} // namespace

int main() {
    try {
        return run();
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("ddnmf: ") + e.what());
    }
}

namespace {

int run() {
    sbi_core::init_logging("ddnmf");
    sbi_core::init_tracing("ddnmf");
    const auto config = nf_config::load("ddnmf", CONFIG_DIR);
    const auto metrics_bind_address = nf_config::require<std::string>(
        config, "metrics_bind_address", "DDNMF_METRICS_BIND_ADDRESS");
    const auto nrf_base =
        nf_config::require<std::string>(config, "nrf_base_url", "DDNMF_NRF_BASE_URL");
    const auto profile_ipv4 = sbi_core::advertised_ipv4_or_die(
        "ddnmf",
        nf_config::require<std::string>(config, "advertised_ipv4", "DDNMF_ADVERTISED_IPV4"),
        nrf_base);
    const auto fqdn = nf_config::require<std::string>(config, "fqdn", "DDNMF_FQDN");
    const auto timeout = std::chrono::milliseconds(between(config, "timeout_ms", 1, 60'000));
    const auto keep = std::chrono::seconds(between(config, "context_seconds", 0, 86'400));

    const auto plmn = nf_config::require<json>(config, "plmn_id");
    const auto mcc = nf_config::require<std::string>(plmn, "mcc");
    const auto mnc = nf_config::require<std::string>(plmn, "mnc");
    const auto digits = [](const std::string& text) {
        return std::ranges::all_of(text, [](unsigned char c) { return std::isdigit(c) != 0; });
    };
    if (mcc.size() != 3 || (mnc.size() != 2 && mnc.size() != 3) || !digits(mcc) || !digits(mnc)) {
        nf_config::fatal("ddnmf: plmn_id must have an mcc of 3 and an mnc of 2 or 3 digits");
    }
    const auto& ch = config.at("prose_charging");
    const auto mode_name = nf_config::require<std::string>(ch, "mode");
    const auto mode = event_charging::parse_mode(mode_name);
    if (!mode) {
        nf_config::fatal("ddnmf: prose_charging.mode must be ECUR, IEC or PEC, not \"" + mode_name +
                         "\"");
    }
    constexpr std::int64_t kMostRatingGroup = 4'294'967'295;
    ddnmf::Rules rules;
    rules.home = {.mcc = std::stoi(mcc), .mnc = std::stoi(mnc)};
    rules.mnc_digits = static_cast<int>(mnc.size());
    read_limits(config, rules);
    rules.charge = {
        .enabled = nf_config::require<bool>(ch, "enabled"),
        .mode = *mode,
        .announcing_rating_group = between(ch, "announcing_rating_group", 0, kMostRatingGroup),
        .monitoring_rating_group = between(ch, "monitoring_rating_group", 0, kMostRatingGroup),
        .match_report_rating_group = between(ch, "match_report_rating_group", 0, kMostRatingGroup)};

    // Before any thread starts, so that every thread leaves these signals to sigwait below.
    sigset_t stop_signals;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals, SIGINT);
    sigaddset(&stop_signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);

    auto valkey = nf_config::state_valkey(config, "DDNMF", "ddnmf");
    if (!valkey.has_value()) {
        nf_config::fatal("ddnmf: redis_url is needed, the discovery entries are kept there");
    }
    nf_config::NfState state(
        std::move(valkey),
        nf_config::optional<std::string>(config, "state_name", "DDNMF_STATE_NAME")
            .value_or("ddnmf"));
    const auto key = read_key(CERTS_DIR "/ddnmf/entries.kek");
    std::unique_ptr<ddnmf::Entries> entries;
    try {
        entries = std::make_unique<ddnmf::Entries>(
            *state.map("entries"),
            key,
            static_cast<std::size_t>(between(config, "max_entries_per_ue", 1, 65'535)));
    } catch (const std::exception& e) {
        nf_config::fatal(std::string("ddnmf: the discovery entries cannot be read: ") + e.what());
    }

    sbi_core::init_metrics(metrics_bind_address);
    auto requests = sbi_core::get_meter("ddnmf")->CreateUInt64Counter(
        "ddnmf_requests_total", "Discovery requests and match reports of phones by result");
    const std::string instance_id = state.instance_id(sbi_core::generate_uuid_v4());
    spdlog::info("ddnmf: starting, nfInstanceId={}", instance_id);

    app_keys::KeySource akma(
        nf_config::require<std::string>(config, "aanf_base_url", "DDNMF_AANF_BASE_URL"),
        nrf_base,
        instance_id,
        fqdn,
        keep,
        timeout,
        ddnmf_tls());
    app_keys::GbaKeySource gba(
        nf_config::require<std::string>(config, "gba_bsf_base_url", "DDNMF_GBA_BSF_BASE_URL"),
        nrf_base,
        instance_id,
        fqdn,
        keep,
        timeout,
        ddnmf_tls());
    ddnmf::UdmSubscriptions subscriptions(
        nf_config::require<std::string>(config, "udm_base_url", "DDNMF_UDM_BASE_URL"),
        rules.home,
        keep,
        timeout,
        ddnmf_tls());

    event_charging::Policy policy;
    policy.log_name = "ddnmf";
    policy.what = "ProSe discovery";
    policy.chf_base_url = nf_config::require<std::string>(ch, "chf_base_url", "DDNMF_CHF_BASE_URL");
    policy.continue_on_chf_failure = nf_config::require<bool>(ch, "continue_on_chf_failure");
    policy.timeout = timeout;
    policy.spool_dir =
        nf_config::optional<std::string>(ch, "spool_dir", "DDNMF_CHARGING_SPOOL_DIR").value_or("");
    if (rules.charge.enabled && policy.spool_dir.empty()) {
        spdlog::warn("ddnmf: no prose_charging.spool_dir -- outcomes the CHF has not taken are "
                     "lost at a restart");
    }
    event_charging::Client charging(policy,
                                    {.node_functionality = "5G_DDNMF",
                                     .instance_id = instance_id,
                                     .plmn_id = ddnmf::plmn_json(rules.home, rules.mnc_digits)},
                                    ddnmf_tls());
    ddnmf::Service service(rules,
                           ddnmf::code_secret(key),
                           *entries,
                           subscriptions,
                           charging,
                           [&](const char* operation, const char* result) {
                               requests->Add(1, {{"operation", operation}, {"result", result}});
                           });

    const json profile{{"nfInstanceId", instance_id},
                       {"nfType", "5G_DDNMF"},
                       {"nfStatus", "REGISTERED"},
                       {"plmnList", json::array({ddnmf::plmn_json(rules.home, rules.mnc_digits)})},
                       {"ipv4Addresses", json::array({profile_ipv4})},
                       {"heartBeatTimer", 30}};
    const std::jthread nrf_lifecycle(run_nrf_lifecycle, instance_id, nrf_base, profile);
    const std::jthread housekeeping([&](const std::stop_token& stop) {
        while (sbi_core::nrf::sleep_unless_stopped(stop, std::chrono::seconds(30))) {
            try {
                entries->expire();
            } catch (const std::exception& e) {
                spdlog::warn("ddnmf: old discovery entries are not removed: {}", e.what());
            }
        }
    });

    const auto address = nf_config::require<std::string>(config, "pc3a_bind_address");
    const app_keys::PhoneListener listener(
        {.name = "ddnmf",
         .media_type = ddnmf::kMediaType,
         .address = address,
         .port = nf_config::require<unsigned short>(config, "pc3a_port"),
         .threads = static_cast<std::size_t>(between(config, "pc3a_threads", 1, 1024)),
         .most_connections =
             static_cast<std::size_t>(between(config, "pc3a_max_connections", 1, 1'000'000))},
        [&](const std::string& name_space,
            const std::string& id) -> std::optional<app_keys::PhoneContext> {
            if (name_space != kAkma && name_space != kGba) {
                return std::nullopt;
            }
            const auto found = name_space == kAkma ? akma.get(id, app_keys::kTls13PskProtocol)
                                                   : gba.get(id, app_keys::kTls13PskProtocol);
            if (!found) {
                spdlog::info("ddnmf: no key for a phone: {}", found.error().why);
                return std::nullopt;
            }
            return *found;
        },
        [&](const app_keys::PhoneContext& phone, const std::string& document) {
            return service.handle(phone.supi, document);
        });
    spdlog::info("ddnmf: PC3a at https://{}:{} (TLS 1.3, key of the SIM), metrics at http://{}/"
                 "metrics",
                 address,
                 listener.port(),
                 metrics_bind_address);
    const auto live_limits = nf_config::on_change({"applications",
                                                   "announce_minutes",
                                                   "monitor_minutes",
                                                   "match_minutes",
                                                   "match_refresh_minutes",
                                                   "max_offset_seconds",
                                                   "match_report_max_age_seconds"},
                                                  [&](const json& settings) {
                                                      auto next = rules;
                                                      read_limits(settings, next);
                                                      service.set(std::move(next));
                                                      spdlog::info("ddnmf: the applications and "
                                                                   "their times are new");
                                                  });
    int signal = 0;
    sigwait(&stop_signals, &signal);
    spdlog::info("ddnmf: signal {}, stopping", signal);
    return 0;
}

} // namespace
