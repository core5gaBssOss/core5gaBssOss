#pragma once

// ADR-0911, N66 and N67: what the BSF gives to a NAF and to a Push-NAF, Nbsp_GBA (TS 29.309
// V19.1.0, TS29309_Nbsp_GBA.yaml; TS 33.220 4.4.6 and 4.5.3, TS 33.223 5.1.3).

#include "sbi_core/http2_server.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <set>
#include <string>
#include <vector>

#include "bootstrapping.hpp"

namespace gba_bsf {

// One NAF of the configuration ("nafs"). It is known by the certificate of its connection.
struct Naf {
    std::string certificate_name;
    std::set<std::string> fqdns;    // the names under which UEs reach it
    std::set<std::uint32_t> gs_ids; // the GAA services whose user security settings it may have
    std::set<std::uint32_t> required_gs_ids; // the user must have settings for these
    std::string naf_group;
    bool private_identity = false; // it may have the IMPI
    bool push = false;             // it may ask for push information
};

// Throws nlohmann::json::exception or std::invalid_argument.
std::vector<Naf> nafs_of(const nlohmann::json& config);

class NafService {
public:
    NafService(std::vector<Naf> nafs,
               std::chrono::seconds longest_push_key,
               Bootstrapping& bootstrapping,
               Subscribers& subscribers);

    sbi_core::http2::Response bootstrapping_info(const sbi_core::http2::Request& req,
                                                 Clock::time_point now);
    sbi_core::http2::Response push_info(const sbi_core::http2::Request& req, Clock::time_point now);

private:
    const Naf* caller(const sbi_core::http2::Request& req) const;

    const std::vector<Naf> nafs_;
    const std::chrono::seconds longest_push_key_;
    Bootstrapping& bootstrapping_;
    Subscribers& subscribers_;
};

} // namespace gba_bsf
