#include "associations.hpp"

#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace pcscf {
namespace {

using namespace std::chrono_literals;
using State = SaSet::State;

constexpr auto kTransactionLife = 32s; // 64*T1 of RFC 3261
constexpr auto kAfterRegistration = 30s;

} // namespace

Associations::Associations(Config config, Ipsec& ipsec)
    : config_(std::move(config)), ipsec_(ipsec) {}

const SaSet* Associations::find(const std::string& ue_ip, std::uint16_t ue_client_port) const {
    const auto found = by_flow_.find({ue_ip, ue_client_port});
    return found == by_flow_.end() ? nullptr : find(found->second);
}

const SaSet* Associations::find(std::uint64_t id) const {
    const auto found = sets_.find(id);
    return found == sets_.end() ? nullptr : &found->second.set;
}

bool Associations::acceptable(const std::string& impi,
                              const std::string& ue_ip,
                              const SaEnd& ue) const {
    const auto others = by_ue_.find(ue_ip);
    return others == by_ue_.end() || std::ranges::none_of(others->second, [&](std::uint64_t id) {
               const auto& set = sets_.at(id).set;
               if (set.state == State::kTemporary && set.impi == impi) {
                   return false;
               }
               const auto spi_taken = [&](std::uint32_t spi) {
                   return spi == set.ue.spi_client || spi == set.ue.spi_server;
               };
               return set.ue.port_client == ue.port_client || spi_taken(ue.spi_client) ||
                      spi_taken(ue.spi_server);
           });
}

std::vector<Associations::Entry*> Associations::sets_of(const std::string& ue_ip) {
    std::vector<Entry*> out;
    if (const auto found = by_ue_.find(ue_ip); found != by_ue_.end()) {
        for (const auto id : found->second) {
            out.push_back(&sets_.at(id));
        }
    }
    return out;
}

std::uint32_t Associations::new_spi(const SaEnd& ue, std::uint32_t other) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        std::uint32_t spi = 0;
        if (RAND_bytes(reinterpret_cast<unsigned char*>(&spi), sizeof spi) != 1) {
            return 0;
        }
        // 7.2: different from the UE's, as both sides use the same keys for both directions.
        if (spi >= 256 && spi != ue.spi_client && spi != ue.spi_server && spi != other &&
            !own_spis_.contains(spi)) {
            return spi;
        }
    }
    return 0;
}

const SaSet* Associations::challenge(const Challenge& c, Clock::time_point now) {
    for (const auto* entry : sets_of(c.ue_ip)) {
        if (entry->set.state == State::kTemporary && entry->set.impi == c.impi) {
            remove(entry->set.id);
        }
    }
    const auto& ue = c.agreement.ue;
    if (sets_.size() >= config_.max_sets || !acceptable(c.impi, c.ue_ip, ue)) {
        return nullptr;
    }

    // 7.4: the server ports stay, the client ports change.
    const auto others = sets_of(c.ue_ip);
    const auto port = std::ranges::find_if(config_.client_ports, [&](std::uint16_t candidate) {
        return std::ranges::none_of(others, [&](const Entry* entry) {
            return entry->set.ue.port_server == ue.port_server &&
                   entry->set.pcscf.port_client == candidate;
        });
    });
    if (port == config_.client_ports.end()) {
        return nullptr; // also keeps the limit of 7.1 rule 3 on the SAs of one user
    }

    SaEnd own{.port_client = *port, .port_server = config_.server_port};
    own.spi_client = new_spi(ue, 0);
    own.spi_server = new_spi(ue, own.spi_client);
    if (own.spi_client == 0 || own.spi_server == 0) {
        return nullptr;
    }

    const Address ue_client{.ip = c.ue_ip, .port = ue.port_client};
    const Address ue_server{.ip = c.ue_ip, .port = ue.port_server};
    const Address own_client{.ip = config_.own_ip, .port = own.port_client};
    const Address own_server{.ip = config_.own_ip, .port = own.port_server};
    const auto& algorithms = c.agreement.algorithms;
    const auto keys = [&](bool to_ue, bool from_server) {
        return esp_keys(algorithms, c.ck, c.ik, to_ue, from_server).value_or(EspKeys{});
    };
    Entry entry;
    entry.sas = {{.from = ue_client,
                  .to = own_server,
                  .spi = own.spi_server,
                  .inbound = true,
                  .algorithms = algorithms,
                  .keys = keys(false, false)},
                 {.from = ue_server,
                  .to = own_client,
                  .spi = own.spi_client,
                  .inbound = true,
                  .algorithms = algorithms,
                  .keys = keys(false, true)},
                 {.from = own_client,
                  .to = ue_server,
                  .spi = ue.spi_server,
                  .inbound = false,
                  .algorithms = algorithms,
                  .keys = keys(true, false)},
                 {.from = own_server,
                  .to = ue_client,
                  .spi = ue.spi_client,
                  .inbound = false,
                  .algorithms = algorithms,
                  .keys = keys(true, true)}};
    for (auto sa = entry.sas.begin(); sa != entry.sas.end(); ++sa) {
        if (!ipsec_.add(*sa)) {
            std::for_each(entry.sas.begin(), sa, [this](const auto& done) { ipsec_.remove(done); });
            return nullptr;
        }
    }
    const auto id = next_id_++;
    entry.set = {.id = id,
                 .impi = c.impi,
                 .ue_ip = c.ue_ip,
                 .ue = ue,
                 .pcscf = own,
                 .client_list = c.client_list,
                 .server_list = server_list(config_.algorithms, own),
                 .state = State::kTemporary,
                 .initiator = c.initiator,
                 .expires = now + config_.challenge_life};
    by_flow_[{c.ue_ip, ue.port_client}] = id;
    by_ue_[c.ue_ip].insert(id);
    own_spis_.insert({own.spi_client, own.spi_server});
    {
        const std::scoped_lock lock(ports_mutex_);
        ports_[{c.ue_ip, ue.port_client}] = own.port_client;
    }
    return &sets_.emplace(id, std::move(entry)).first->second.set;
}

void Associations::used(std::uint64_t id, Clock::time_point now) {
    const auto found = sets_.find(id);
    if (found == sets_.end() || found->second.set.state != State::kNew) {
        return;
    }
    auto& fresh = found->second.set;
    fresh.state = State::kCurrent;
    for (auto* entry : sets_of(fresh.ue_ip)) {
        auto& set = entry->set;
        if (set.id != id && set.state == State::kCurrent && set.impi == fresh.impi) {
            set.state = State::kOld;
            set.expires = std::min(set.expires, now + kTransactionLife);
        }
    }
    refresh_towards(fresh.ue_ip);
}

void Associations::registered(std::uint64_t id, std::chrono::seconds life, Clock::time_point now) {
    const auto found = sets_.find(id);
    if (found == sets_.end()) {
        return;
    }
    auto& set = found->second.set;
    const auto until = now + life + kAfterRegistration;
    if (set.state != State::kTemporary) {
        set.expires = std::max(set.expires, until);
        return;
    }
    // Table 5.2.2-1: only the set the challenged REGISTER came in over stays beside the new one.
    auto latest = until;
    bool reauthentication = false;
    for (auto* entry : sets_of(set.ue_ip)) {
        auto& other = entry->set;
        if (other.id == id || other.impi != set.impi) {
            continue;
        }
        if (other.id == set.initiator) {
            latest = std::max(latest, other.expires);
            other.state = State::kCurrent;
            reauthentication = true;
        } else {
            remove(other.id);
        }
    }
    set.state = reauthentication ? State::kNew : State::kCurrent;
    set.expires = latest;
    refresh_towards(set.ue_ip);
}

void Associations::wind_down(const std::string& impi,
                             const std::string& ue_ip,
                             Clock::time_point now) {
    for (auto* entry : sets_of(ue_ip)) {
        if (entry->set.impi == impi) {
            entry->set.expires = std::min(entry->set.expires, now + kTransactionLife);
        }
    }
}

void Associations::wind_down(std::uint64_t id, Clock::time_point now) {
    if (const auto found = sets_.find(id); found != sets_.end()) {
        auto& expires = found->second.set.expires;
        expires = std::min(expires, now + kTransactionLife);
    }
}

void Associations::expire(Clock::time_point now) {
    std::vector<std::uint64_t> over;
    for (const auto& [id, entry] : sets_) {
        if (entry.set.expires <= now) {
            over.push_back(id);
        }
    }
    std::ranges::for_each(over, [this](std::uint64_t id) { remove(id); });
}

void Associations::remove(std::uint64_t id) {
    const auto entry = sets_.find(id);
    for (const auto& sa : entry->second.sas) {
        ipsec_.remove(sa);
    }
    const auto& set = entry->second.set;
    const std::pair flow{set.ue_ip, set.ue.port_client};
    by_flow_.erase(flow);
    own_spis_.erase(set.pcscf.spi_client);
    own_spis_.erase(set.pcscf.spi_server);
    if (const auto ue = by_ue_.find(set.ue_ip); ue->second.erase(id) && ue->second.empty()) {
        by_ue_.erase(ue);
    }
    {
        const std::scoped_lock lock(ports_mutex_);
        ports_.erase(flow);
        towards_.erase({set.ue_ip, set.ue.port_server});
        users_.erase(flow);
        users_.erase({set.ue_ip, set.ue.port_server});
    }
    const auto ue_ip = set.ue_ip;
    sets_.erase(entry);
    refresh_towards(ue_ip);
}

namespace {

// 33.203 7.4: requests to the UE take the old set until the UE has used the new one.
int rank(const SaSet& set) {
    switch (set.state) {
        case SaSet::State::kCurrent:
            return 3;
        case SaSet::State::kNew:
            return 2;
        case SaSet::State::kOld:
            return 1;
        case SaSet::State::kTemporary:
            break;
    }
    return 0;
}

} // namespace

const SaSet* Associations::towards(const std::string& impi, const std::string& ue_ip) const {
    const SaSet* best = nullptr;
    if (const auto ids = by_ue_.find(ue_ip); ids != by_ue_.end()) {
        for (const auto id : ids->second) {
            const auto& set = sets_.at(id).set;
            if (set.impi == impi && rank(set) > (best == nullptr ? 0 : rank(*best))) {
                best = &set;
            }
        }
    }
    return best;
}

void Associations::refresh_towards(const std::string& ue_ip) {
    std::map<std::uint16_t, const SaSet*> best; // by the UE's server port
    for (const auto* entry : sets_of(ue_ip)) {
        auto& known = best[entry->set.ue.port_server];
        if (rank(entry->set) > (known == nullptr ? 0 : rank(*known))) {
            known = &entry->set;
        }
    }
    const std::scoped_lock lock(ports_mutex_);
    for (const auto* entry : sets_of(ue_ip)) {
        if (rank(entry->set) > 0) {
            users_[{ue_ip, entry->set.ue.port_client}] = entry->set.impi;
            users_[{ue_ip, entry->set.ue.port_server}] = entry->set.impi;
        }
    }
    for (const auto& [port, set] : best) {
        if (set != nullptr) {
            towards_[{ue_ip, port}] = set->pcscf.port_client;
        }
    }
}

std::optional<std::uint16_t> Associations::client_port_towards(const std::string& ue_ip,
                                                               std::uint16_t ue_server_port) const {
    const std::scoped_lock lock(ports_mutex_);
    const auto found = towards_.find({ue_ip, ue_server_port});
    return found == towards_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<std::string> Associations::user(const std::string& ue_ip,
                                              std::uint16_t ue_port) const {
    const std::scoped_lock lock(ports_mutex_);
    const auto found = users_.find({ue_ip, ue_port});
    return found == users_.end() ? std::nullopt : std::optional(found->second);
}

std::optional<std::uint16_t> Associations::client_port(const std::string& ue_ip,
                                                       std::uint16_t ue_port) const {
    const std::scoped_lock lock(ports_mutex_);
    const auto found = ports_.find({ue_ip, ue_port});
    return found == ports_.end() ? std::nullopt : std::optional(found->second);
}

} // namespace pcscf
