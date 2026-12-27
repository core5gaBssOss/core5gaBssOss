#include "ue_security_context_store.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "aka_crypto/nas_security.hpp"
#include "slice_admission.hpp"

namespace amf {

namespace {

// docs/DECISIONS.md ADR-0444: tmsi is this store's whole key -- the natural sharding unit is the
// UE itself, identified by the same tmsi ServiceRequest presents back. router.tag() is a no-op in
// single-node mode (byte-identical key, unchanged since before ADR-0444) and wraps the hex tmsi in
// a Valkey Cluster hash tag in cluster mode.
std::string context_key(const nf_config::RedisRouter& router, std::uint32_t tmsi) {
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%08x", tmsi);
    return "amf:uesecctx:" + router.tag(hex);
}

std::string to_hex(const std::vector<std::uint8_t>& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const auto b : bytes) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

std::vector<std::uint8_t> from_hex(const std::string& hex) {
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

} // namespace

void UeSecurityContextStore::put(std::uint32_t tmsi, const UeSecurityContext& context) {
    const auto key = context_key(redis_, tmsi);
    // In one command: a reader never finds half of it.
    std::vector<std::pair<std::string, std::string>> fields;
    fields.emplace_back("supi", context.supi);
    fields.emplace_back("kamf", to_hex({context.kamf.begin(), context.kamf.end()}));
    fields.emplace_back("ngksi", std::to_string(context.ngksi));
    fields.emplace_back("uplink_count", std::to_string(context.uplink_count));
    fields.emplace_back("downlink_count", std::to_string(context.downlink_count));
    fields.emplace_back("ue_sec_cap", to_hex(context.ue_security_capability));
    fields.emplace_back("nea", std::to_string(context.nas_algorithms.ciphering));
    fields.emplace_back("nia", std::to_string(context.nas_algorithms.integrity));
    fields.emplace_back("allowed_nssai", to_string(context.allowed_nssai));
    fields.emplace_back("pending_nssai", to_string(context.pending_nssai));
    fields.emplace_back("untold_nssai", to_string(context.untold_nssai));
    fields.emplace_back("access", std::to_string(static_cast<int>(context.access)));
    fields.emplace_back("sms_allowed", context.sms_allowed ? "1" : "0");
    fields.emplace_back("pei", context.pei.value_or(""));
    fields.emplace_back("s1_cap", to_hex(context.s1_ue_network_capability));
    fields.emplace_back("eps_alg", // EEA, then EIA; empty: the UE has not been told any
                        context.eps_algorithms.has_value()
                            ? std::to_string(context.eps_algorithms->ciphering) +
                                  std::to_string(context.eps_algorithms->integrity)
                            : "");
    if (context.as_keys.has_value()) {
        fields.emplace_back("as_nh",
                            to_hex({context.as_keys->nh.begin(), context.as_keys->nh.end()}));
        fields.emplace_back("as_ncc", std::to_string(context.as_keys->ncc));
    }
    redis_.with_idempotent([&](auto& r) { r.hset(key, fields.begin(), fields.end()); });
}

std::optional<UeSecurityContext> UeSecurityContextStore::get(std::uint32_t tmsi) {
    const auto key = context_key(redis_, tmsi);
    std::vector<sw::redis::OptionalString> values;
    redis_.with_idempotent([&](auto& r) {
        values.clear();
        r.hmget(key,
                {"supi",
                 "kamf",
                 "ngksi",
                 "uplink_count",
                 "downlink_count",
                 "ue_sec_cap",
                 "nea",
                 "nia",
                 "allowed_nssai",
                 "as_nh",
                 "as_ncc",
                 "access",
                 "sms_allowed",
                 "pei",
                 "pending_nssai",
                 "untold_nssai",
                 "s1_cap",
                 "eps_alg"},
                std::back_inserter(values));
    });
    // sw::redis::Optional<T> is redis-plus-plus's own pre-C++17 Optional (`explicit operator
    // bool()`), not std::optional -- same real API confirmed via compilation this project's own
    // P4.8 pass already found (nfs/chf/src/stores.cpp).
    if (!values[0]) {
        return std::nullopt;
    }
    UeSecurityContext context;
    context.supi = *values[0];
    const auto kamf_bytes = values[1] ? from_hex(*values[1]) : std::vector<std::uint8_t>{};
    if (kamf_bytes.size() != context.kamf.size()) {
        spdlog::warn("amf: UeSecurityContext for tmsi={:08x} has malformed kamf, dropping", tmsi);
        return std::nullopt;
    }
    std::copy(kamf_bytes.begin(), kamf_bytes.end(), context.kamf.begin());
    context.ngksi = values[2] ? static_cast<std::uint8_t>(std::stoul(*values[2])) : 0;
    context.uplink_count = values[3] ? static_cast<std::uint32_t>(std::stoul(*values[3])) : 0;
    context.downlink_count = values[4] ? static_cast<std::uint32_t>(std::stoul(*values[4])) : 0;
    context.ue_security_capability = values[5] ? from_hex(*values[5]) : std::vector<std::uint8_t>{};
    if (values[11] && *values[11] == "2") {
        context.access = Access::NonThreeGpp;
    }
    context.sms_allowed = values[12] && *values[12] == "1";
    if (values[13] && !values[13]->empty()) {
        context.pei = *values[13];
    }
    context.s1_ue_network_capability =
        values[16] ? from_hex(*values[16]) : std::vector<std::uint8_t>{};
    if (values[17] && values[17]->size() == 2) {
        const auto algorithm = [&](std::size_t at) {
            return static_cast<std::uint8_t>((values[17]->at(at) - '0') & 7);
        };
        context.eps_algorithms =
            NasAlgorithms{.ciphering = algorithm(0), .integrity = algorithm(1)};
    }
    const auto nea = values[6] ? std::stoul(*values[6]) : 2;
    const auto nia = values[7] ? std::stoul(*values[7]) : 2;
    if (nea > 7 || nia > 7 || !aka_crypto::nas_ciphering_implemented(static_cast<uint8_t>(nea)) ||
        !aka_crypto::nas_integrity_implemented(static_cast<uint8_t>(nia))) {
        spdlog::warn("amf: UeSecurityContext for tmsi={:08x} names NAS algorithms this AMF does "
                     "not have (NEA{}/NIA{}), dropping",
                     tmsi,
                     nea,
                     nia);
        return std::nullopt;
    }
    context.nas_algorithms = {static_cast<std::uint8_t>(nea), static_cast<std::uint8_t>(nia)};
    for (const auto& [value, slices] : {std::pair{&values[8], &context.allowed_nssai},
                                        std::pair{&values[14], &context.pending_nssai},
                                        std::pair{&values[15], &context.untold_nssai}}) {
        if (*value) {
            *slices = nssai_from_json(
                nlohmann::json::parse(**value, nullptr, /*allow_exceptions=*/false));
        }
    }
    if (values[9] && values[10]) {
        const auto nh = from_hex(*values[9]);
        AsKeys keys;
        if (nh.size() == keys.nh.size()) {
            std::copy(nh.begin(), nh.end(), keys.nh.begin());
            keys.ncc = static_cast<std::uint8_t>(std::stoul(*values[10]) & 0x07);
            context.as_keys = keys;
        }
    }
    return context;
}

std::uint32_t UeSecurityContextStore::next_uplink_count(std::uint32_t tmsi) {
    const auto key = context_key(redis_, tmsi);
    const auto new_value = redis_.with([&](auto& r) { return r.hincrby(key, "uplink_count", 1); });
    return static_cast<std::uint32_t>(new_value - 1);
}

std::uint32_t UeSecurityContextStore::next_downlink_count(std::uint32_t tmsi) {
    const auto key = context_key(redis_, tmsi);
    const auto new_value =
        redis_.with([&](auto& r) { return r.hincrby(key, "downlink_count", 1); });
    return static_cast<std::uint32_t>(new_value - 1);
}

void UeSecurityContextStore::advance_uplink_count(std::uint32_t tmsi, std::uint32_t next) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) {
        const auto current = r.hget(key, "uplink_count");
        if (!current || std::stoul(*current) < next) {
            r.hset(key, "uplink_count", std::to_string(next));
        }
    });
}

void UeSecurityContextStore::advance_downlink_count(std::uint32_t tmsi, std::uint32_t next) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) {
        const auto current = r.hget(key, "downlink_count");
        if (current && std::stoul(*current) < next) {
            r.hset(key, "downlink_count", std::to_string(next));
        }
    });
}

void UeSecurityContextStore::settle_downlink_count(std::uint32_t tmsi, std::uint32_t next) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) {
        if (r.hexists(key, "downlink_count")) {
            r.hset(key, "downlink_count", std::to_string(next));
        }
    });
}

void UeSecurityContextStore::save_as_keys(std::uint32_t tmsi, const AsKeys& keys) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) {
        r.hset(key, "as_nh", to_hex({keys.nh.begin(), keys.nh.end()}));
        r.hset(key, "as_ncc", std::to_string(keys.ncc));
    });
}

void UeSecurityContextStore::start_as_keys(std::uint32_t tmsi,
                                           const aka_crypto::Kamf& kamf,
                                           std::uint32_t count) {
    const auto kgnb = aka_crypto::derive_kgnb(kamf, count, aka_crypto::kAccessType3gpp);
    save_as_keys(tmsi, {aka_crypto::derive_nh(kamf, kgnb), 1});
}

AsKeys UeSecurityContextStore::next_as_keys(std::uint32_t tmsi, const UeSecurityContext& context) {
    AsKeys keys;
    if (context.as_keys.has_value()) {
        keys = *context.as_keys;
    } else { // stored by an AMF before ADR-0882: the KgNB is not known, this is the likely one
        const auto count = context.uplink_count == 0 ? 0 : context.uplink_count - 1;
        const auto kgnb = aka_crypto::derive_kgnb(context.kamf, count, aka_crypto::kAccessType3gpp);
        keys = {aka_crypto::derive_nh(context.kamf, kgnb), 1};
    }
    keys.nh = aka_crypto::derive_nh(context.kamf, keys.nh);
    keys.ncc = static_cast<std::uint8_t>((keys.ncc + 1) & 0x07);
    save_as_keys(tmsi, keys);
    return keys;
}

void UeSecurityContextStore::set_slices(std::uint32_t tmsi,
                                        const Nssai& allowed,
                                        const Nssai& pending,
                                        const Nssai& untold) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) {
        if (!r.hexists(key, "supi")) { // removed meanwhile
            return;
        }
        r.hset(key, "allowed_nssai", to_string(allowed));
        r.hset(key, "pending_nssai", to_string(pending));
        r.hset(key, "untold_nssai", to_string(untold));
    });
}

void UeSecurityContextStore::remove(std::uint32_t tmsi) {
    const auto key = context_key(redis_, tmsi);
    redis_.with_idempotent([&](auto& r) { r.del(key); });
}

std::uint32_t UeSecurityContextStore::allocate_tmsi() {
    // A single, deliberately untagged, global counter -- not per-UE, so there is no "one UE's own
    // slot" for it to join; it lives on whatever slot CRC16("amf:next_tmsi") maps to in cluster
    // mode, same as CHF's own global sequence counters (docs/DECISIONS.md ADR-0444).
    return static_cast<std::uint32_t>(redis_.with([](auto& r) { return r.incr("amf:next_tmsi"); }));
}

} // namespace amf
