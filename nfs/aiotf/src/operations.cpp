#include "operations.hpp"

#include "sbi_core/uuid.hpp"

#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"

namespace aiotf {

using nlohmann::json;
namespace n2 = ngap::aiot;
namespace nas = aiot::nas;

namespace {

// After it a node that does not say that it has released a session is no longer waited for.
constexpr auto kReleaseTime = std::chrono::seconds(30);
constexpr std::size_t kMostRands = 50;       // of one request to the ADM
constexpr std::size_t kMostTold = 1000;      // devices in one notification
constexpr std::size_t kMostWaiting = 0xFFFF; // of a session: maxnoofDevices of a reader

// CauseNas of TS 38.413.
constexpr n2::Cause kNormalRelease{n2::Cause::kNas, 0};
constexpr n2::Cause kUnspecified{n2::Cause::kNas, 3};

std::string text(const aiot::Bytes& octets) {
    return aka_crypto::eap::base64_encode(octets);
}

// AIoTDevFailCause of TS29569_Naiotf_AIoT.yaml.
const char* name_of(nas::Cause cause) {
    switch (cause) {
        case nas::Cause::InvalidParameters:
            return "COMMAND_TYPE_SPECIFIC_PARAMETERS_INVALID";
        case nas::Cause::LowEnergy:
            return "LOW_ENERGY";
        case nas::Cause::InvalidMandatoryInformation:
            return "INVALID_MANDATORY_INFORMATION";
        case nas::Cause::MessageTypeNotImplemented:
            return "MESSAGE_TYPE_NON_EXISTENT_OR_NOT_IMPLEMENTED";
        default:
            return "ERROR_UNSPECIFIED";
    }
}
json failure(nas::Cause cause) {
    return {{"failCause", name_of(cause)}};
}

nas::Protected command_of(const Request& request) {
    switch (request.command) {
        case Command::Read:
            return nas::ReadCommand{request.offset, request.length, std::nullopt};
        case Command::Write:
            return nas::WriteCommand{request.offset, request.data, std::nullopt};
        default:
            return nas::DisableCommand{};
    }
}
// How long the good answer is.
std::uint16_t answer_octets(const Request& request, const aiot::CommandKeys& keys, bool cipher) {
    const nas::Protected answer =
        request.command == Command::Read
            ? nas::Protected(nas::ReadComplete{aiot::Bytes(request.length, 0), std::nullopt})
        : request.command == Command::Write ? nas::Protected(nas::WriteComplete{})
                                            : nas::Protected(nas::DisableComplete{});
    return static_cast<std::uint16_t>(
        nas::protect(answer, keys, cipher, nas::Direction::FromDevice).size());
}

// The result of the command, as members of a DevicesRepInfo; nothing when the answer is to another
// command.
std::optional<json> result_of(Command command, const nas::Protected& answer) {
    if (const auto* read = std::get_if<nas::ReadComplete>(&answer);
        read != nullptr && command == Command::Read) {
        return std::optional<json>(json{{"readCmdRep", text(read->data)}});
    }
    if ((std::holds_alternative<nas::WriteComplete>(answer) && command == Command::Write) ||
        (std::holds_alternative<nas::DisableComplete>(answer) && command == Command::Disable)) {
        return std::optional<json>(json::object());
    }
    if (const auto* reject = std::get_if<nas::ReadReject>(&answer);
        reject != nullptr && command == Command::Read) {
        return std::optional<json>(failure(reject->cause));
    }
    if (const auto* reject = std::get_if<nas::WriteReject>(&answer);
        reject != nullptr && command == Command::Write) {
        return std::optional<json>(failure(reject->cause));
    }
    if (const auto* status = std::get_if<nas::Status>(&answer)) {
        return std::optional<json>(failure(status->cause));
    }
    return std::nullopt;
}

} // namespace

Operations::Operations(Settings settings, Outside outside)
    : settings_(std::move(settings)), outside_(std::move(outside)) {
    // Not where the last run began: a node may still have its sessions.
    if (RAND_bytes(reinterpret_cast<unsigned char*>(&last_correlation_),
                   sizeof(last_correlation_)) != 1) {
        last_correlation_ = 0;
    }
    for (std::size_t i = 0; i < std::max<std::size_t>(settings_.workers, 1); ++i) {
        shards_.push_back(std::make_unique<Shard>());
    }
    restore();
}

Operations::Shard& Operations::shard_of(const std::string& operation) {
    return *shards_[std::hash<std::string>{}(operation) % shards_.size()];
}

bool Operations::post(Shard& shard, std::function<void()> job) {
    return shard.worker.try_post([job = std::move(job)] {
        try {
            job();
        } catch (const std::exception& e) {
            spdlog::error("aiotf: {}", e.what());
        }
    });
}

std::size_t Operations::running() {
    const std::lock_guard lock(mutex_);
    return running_;
}

std::optional<std::uint16_t> Operations::new_correlation() {
    const std::lock_guard lock(mutex_);
    if (correlations_.size() > 0xFFFF) {
        return std::nullopt;
    }
    while (!correlations_.insert(++last_correlation_).second) {
    }
    return last_correlation_;
}

std::string Operations::callback_of(const Operation& op, std::uint16_t correlation) const {
    return settings_.callback + "/" + op.id + "/" + std::to_string(correlation);
}

std::optional<std::string>
Operations::begin(Request request, std::vector<Chosen> where, const aiot::Rand& rand_n) {
    {
        const std::lock_guard lock(mutex_);
        if (running_ >= settings_.most_operations) {
            return std::nullopt;
        }
        ++running_;
    }
    auto op = std::make_shared<Operation>();
    op->id = sbi_core::generate_uuid_v4();
    op->rand_n = rand_n;
    // One session per node, and per device when they are named: an Inventory Request pages one
    // device, or those of a filter (TS 38.413 9.3.3.73).
    std::vector<std::optional<aiot::Bytes>> targets(request.devices.begin(), request.devices.end());
    if (targets.empty()) {
        targets.emplace_back();
    }
    bool good = true;
    for (const auto& chosen : where) {
        for (const auto& target : targets) {
            const auto correlation = new_correlation();
            good = good && correlation.has_value();
            if (good) {
                auto& session = op->sessions[*correlation];
                session.node = chosen.node;
                session.where = chosen;
                session.device = target;
            }
        }
    }
    op->request = std::move(request);
    auto& shard = shard_of(op->id);
    const auto id = op->id;
    if (!good || !post(shard, [this, &shard, op] {
            auto& mine = shard.operations.emplace(op->id, std::move(*op)).first->second;
            start(mine);
            save(mine);
            if (mine.sessions.empty()) {
                shard.operations.erase(mine.id);
            }
        })) {
        const std::lock_guard lock(mutex_);
        for (const auto& [correlation, session] : op->sessions) {
            correlations_.erase(correlation);
        }
        --running_;
        return std::nullopt;
    }
    return id;
}

void Operations::start(Operation& op) {
    const auto& request = op.request;
    std::vector<std::uint16_t> all;
    for (auto& [correlation, session] : op.sessions) {
        all.push_back(correlation);
        session.deadline = Clock::now() + settings_.time_limit;
    }
    save(op); // its first answer may come to the next start
    for (const auto correlation : all) {
        auto& session = op.sessions.at(correlation);
        n2::InventoryRequest inventory{.correlation = correlation,
                                       .whom = {},
                                       .readers = session.where.readers,
                                       .areas = session.where.areas,
                                       .rand_n = {op.rand_n.begin(), op.rand_n.end()}};
        nas::InventoryReport expected;
        if (session.device.has_value() || request.filter.has_value()) {
            const auto bits = session.device.has_value()
                                  ? aiot::encode_identification(aiot::PermanentId{*session.device})
                                  : aiot::encode_identification(aiot::Filter{*request.filter});
            inventory.whom = {session.device.has_value() ? n2::Identification::kSingle
                                                         : n2::Identification::kGroup,
                              bits.octets,
                              bits.count};
            expected.device_id = session.device;
        }
        // TS 23.369 5.4
        inventory.report_octets = static_cast<std::uint16_t>(nas::encode(expected).size());
        inventory.devices = session.device.has_value() ? std::uint16_t{1} : request.about;
        if (request.interval.has_value()) {
            inventory.tenth_seconds = static_cast<std::uint16_t>(
                std::min<std::int64_t>(request.interval->count(), 25) * 10); // at most 25.6 s
        }
        inventory.command_follows = request.command != Command::None;
        const auto& node = settings_.nodes.at(session.node);
        const auto transfer = n2::encode_transfer(n2::Kind::InventoryRequest, inventory);
        if (transfer.empty() || !outside_.deliver(node,
                                                  n2::Kind::InventoryRequest,
                                                  correlation,
                                                  std::nullopt,
                                                  transfer,
                                                  callback_of(op, correlation))) {
            spdlog::warn("aiotf: operation {}: gNB {} was not reached", op.id, node.id.dump());
            drop(op, correlation);
        }
    }
    tell(op);
}

// The session is over at the node, too.
void Operations::drop(Operation& op, std::uint16_t correlation) {
    op.sessions.erase(correlation);
    const std::lock_guard lock(mutex_);
    correlations_.erase(correlation);
}

bool Operations::message(const std::string& operation,
                         std::uint16_t correlation,
                         n2::Kind kind,
                         aiot::Bytes transfer) {
    auto& shard = shard_of(operation);
    return post(shard,
                [this, &shard, operation, correlation, kind, transfer = std::move(transfer)] {
                    const auto it = shard.operations.find(operation);
                    if (it == shard.operations.end()) {
                        return;
                    }
                    take(it->second, correlation, kind, transfer);
                    tell(it->second);
                    save(it->second);
                    if (it->second.sessions.empty()) {
                        shard.operations.erase(it);
                    }
                });
}

void Operations::take(Operation& op,
                      std::uint16_t correlation,
                      n2::Kind kind,
                      const aiot::Bytes& octets) {
    const auto it = op.sessions.find(correlation);
    if (it == op.sessions.end()) {
        return;
    }
    auto& session = it->second;
    const auto transfer = n2::read_transfer(kind, octets);
    if (!transfer.has_value()) {
        spdlog::warn("aiotf: operation {}: a {} that cannot be read", op.id, n2::name_of(kind));
        return;
    }
    switch (kind) {
        case n2::Kind::InventoryResponse:
            return;
        case n2::Kind::InventoryFailure:
            spdlog::warn("aiotf: operation {}: gNB {} refuses the inventory",
                         op.id,
                         settings_.nodes.at(session.node).id.dump());
            drop(op, correlation);
            return;
        case n2::Kind::SessionReleaseComplete:
            // Also one that it was not asked for: nothing more will come.
            for (auto& [id, waiting] : session.waiting) {
                add(op, session, waiting.reader, waiting.device, failure(nas::Cause::Unspecified));
            }
            drop(op, correlation);
            return;
        case n2::Kind::SessionReleaseRequest:
            finish(op, correlation, session, std::get<n2::Because>(*transfer).cause);
            return;
        case n2::Kind::InventoryReport:
            if (!session.finished) {
                take_report(op, correlation, session, std::get<n2::InventoryReport>(*transfer));
            }
            break;
        case n2::Kind::CommandResponse:
            take_answer(op, session, std::get<n2::CommandResponse>(*transfer));
            break;
        case n2::Kind::CommandFailure: {
            const auto& failed = std::get<n2::Because>(*transfer);
            const auto waiting = session.waiting.find(failed.device.value_or(0));
            if (waiting != session.waiting.end()) {
                add(op,
                    session,
                    waiting->second.reader,
                    waiting->second.device,
                    failure(nas::Cause::Unspecified));
                session.waiting.erase(waiting);
            }
            break;
        }
        default:
            return; // to a node, not from it
    }
    if (session.inventoried && session.waiting.empty()) {
        finish(op, correlation, session, kNormalRelease);
    }
}

void Operations::take_report(Operation& op,
                             std::uint16_t correlation,
                             Session& session,
                             const n2::InventoryReport& report) {
    struct Answer {
        std::uint16_t reader;
        const n2::InventoryReport::Device* device;
        nas::InventoryReport nas;
    };
    // Who must have answered: a named device, else what the device itself says, else one of the
    // filter's or of all (TS 33.369 5.2.2 step 7).
    std::map<std::optional<aiot::Bytes>, std::vector<Answer>> answers;
    for (const auto& reader : report.readers) {
        for (const auto& device : reader.devices) {
            auto nas = nas::decode_report(device.nas);
            if (!nas.has_value()) {
                spdlog::warn("aiotf: operation {}: a device's report: {}", op.id, nas.error());
                ++op.not_authentic;
                outside_.count("unreadable", 1);
                continue;
            }
            const auto who = session.device.has_value() ? session.device : nas->device_id;
            answers[who].push_back({reader.index, &device, std::move(*nas)});
        }
    }
    for (const auto& [who, list] : answers) {
        for (std::size_t from = 0; from < list.size(); from += kMostRands) {
            const auto part =
                std::span(list).subspan(from, std::min(kMostRands, list.size() - from));
            json request{{"randN", aka_crypto::to_hex(op.rand_n)}, {"randDlist", json::array()}};
            for (const auto& answer : part) {
                request["randDlist"].push_back(aka_crypto::to_hex(answer.nas.rand_d));
            }
            if (who.has_value()) {
                request["aiotDevPermId"] = text(*who);
            } else if (op.request.filter.has_value()) {
                request["filteringInfo"] = text(*op.request.filter);
            }
            const auto sets = outside_.authentication(request).value_or(json::array());
            for (const auto& answer : part) {
                const auto rand_d = aka_crypto::to_hex(answer.nas.rand_d);
                std::optional<aiot::Bytes> device;
                for (const auto& set : sets) {
                    if (set.at("randD") != rand_d) {
                        continue;
                    }
                    for (const auto& entry : set.at("authDataSet")) {
                        const auto expected =
                            aka_crypto::from_hex<8>(entry.at("xres").get<std::string>());
                        if (expected.has_value() && CRYPTO_memcmp(expected->data(),
                                                                  answer.nas.res.data(),
                                                                  expected->size()) == 0) {
                            device = who.has_value()
                                         ? who
                                         : aka_crypto::eap::base64_decode(
                                               entry.at("aiotDevPermId").get<std::string>());
                        }
                    }
                }
                if (!device.has_value()) {
                    ++op.not_authentic;
                    outside_.count("not_authentic", 1);
                    continue;
                }
                found(op, correlation, session, answer.reader, *answer.device, answer.nas, *device);
            }
        }
    }
    session.inventoried = session.inventoried || report.complete;
}

void Operations::found(Operation& op,
                       std::uint16_t correlation,
                       Session& session,
                       std::uint16_t reader,
                       const n2::InventoryReport::Device& answer,
                       const nas::InventoryReport& nas,
                       const aiot::Bytes& device) {
    if (!op.request.concerns(device)) {
        // Of a filter or area that is wider than what the AF may reach.
        outside_.count("not_for_this_af", 1);
        return;
    }
    if (!op.found.insert(device).second) {
        return; // two readers have heard it
    }
    outside_.count("authentic", 1);
    outside_.seen(device);
    if (op.request.command == Command::None) {
        add(op, session, reader, device, json::object());
        return;
    }
    const auto key = answer.id.has_value() && session.waiting.size() < kMostWaiting &&
                             !session.waiting.contains(*answer.id)
                         ? outside_.session_key(device, op.rand_n, nas.rand_d)
                         : std::nullopt;
    if (!key.has_value()) {
        spdlog::warn("aiotf: operation {}: a device cannot be sent its command", op.id);
        add(op, session, reader, device, failure(nas::Cause::Unspecified));
        return;
    }
    const auto keys = aiot::command_keys(*key);
    const n2::CommandRequest command{
        correlation,
        *answer.id,
        nas::protect(command_of(op.request), keys, settings_.cipher, nas::Direction::ToDevice),
        answer_octets(op.request, keys, settings_.cipher)};
    if (!outside_.deliver(settings_.nodes.at(session.node),
                          n2::Kind::CommandRequest,
                          correlation,
                          command.device,
                          n2::encode_transfer(n2::Kind::CommandRequest, command),
                          callback_of(op, correlation))) {
        add(op, session, reader, device, failure(nas::Cause::Unspecified));
        return;
    }
    session.waiting.emplace(*answer.id, Waiting{device, nas.rand_d, keys, reader});
}

void Operations::take_answer(Operation& op, Session& session, const n2::CommandResponse& answer) {
    const auto it = session.waiting.find(answer.device);
    if (it == session.waiting.end()) {
        return;
    }
    auto& waiting = it->second;
    if (!waiting.keys.has_value()) { // of the run before
        if (const auto key = outside_.session_key(waiting.device, op.rand_n, waiting.rand_d)) {
            waiting.keys = aiot::command_keys(*key);
        }
    }
    if (!waiting.keys.has_value()) {
        spdlog::warn("aiotf: operation {}: no key for a device's answer", op.id);
        return;
    }
    const auto taken = nas::unprotect(answer.nas, *waiting.keys, nas::Direction::FromDevice);
    if (!taken.has_value() && !taken.error().cause.has_value()) {
        // Not from the device: it is discarded, and the device may still answer.
        spdlog::warn(
            "aiotf: operation {}: an answer that is discarded: {}", op.id, taken.error().why);
        outside_.count("answer_not_authentic", 1);
        return;
    }
    auto result = taken.has_value() ? result_of(op.request.command, taken->message) : std::nullopt;
    add(op,
        session,
        waiting.reader,
        waiting.device,
        result.value_or(failure(nas::Cause::Unspecified)));
    session.waiting.erase(it);
}

void Operations::add(Operation& op,
                     const Session& session,
                     std::uint16_t reader,
                     const aiot::Bytes& device,
                     json result) {
    result["deviceId"] = text(device);
    if (op.request.locations) {
        for (const auto& known : settings_.nodes.at(session.node).readers) {
            if (known.index == reader && !known.location.is_null()) {
                result["deviceLocInfo"] = known.location;
            }
        }
    }
    op.results.push_back(std::move(result));
}

void Operations::finish(Operation& op,
                        std::uint16_t correlation,
                        Session& session,
                        const n2::Cause& cause) {
    for (const auto& [id, waiting] : session.waiting) {
        add(op, session, waiting.reader, waiting.device, failure(nas::Cause::Unspecified));
    }
    session.waiting.clear();
    if (std::exchange(session.finished, true)) {
        return;
    }
    session.deadline = Clock::now() + kReleaseTime;
    const n2::Because release{correlation, std::nullopt, cause};
    if (!outside_.deliver(settings_.nodes.at(session.node),
                          n2::Kind::SessionReleaseCommand,
                          correlation,
                          std::nullopt,
                          n2::encode_transfer(n2::Kind::SessionReleaseCommand, release),
                          callback_of(op, correlation))) {
        drop(op, correlation); // `session` is gone
    }
}

void Operations::tell(Operation& op) {
    if (op.ended) {
        return;
    }
    const bool last = std::ranges::all_of(
        op.sessions, [](const auto& session) { return session.second.finished; });
    do {
        json notification{{"transId", op.id}};
        if (!op.results.empty()) {
            const auto count = std::min(op.results.size(), kMostTold);
            const auto end = op.results.begin() + static_cast<std::ptrdiff_t>(count);
            notification["devicesRepData"] = json(op.results.begin(), end);
            op.results.erase(op.results.begin(), end);
            op.told_any = true;
        } else if (!last) {
            return;
        }
        if (last && op.results.empty()) {
            notification["lastRepInd"] = true;
            if (!op.told_any) {
                notification["failCause"] =
                    op.not_authentic > 0 ? "AUTH_FAILURE" : "NO_SUCC_INV_RESP";
            }
            op.ended = true;
        }
        outside_.notify(op.request.notify, notification);
    } while (!op.results.empty());
    if (op.ended) {
        spdlog::info("aiotf: operation {} of AF {} has ended, {} devices",
                     op.id,
                     op.request.af,
                     op.found.size());
        const std::lock_guard lock(mutex_);
        --running_;
    }
}

void Operations::look_at_the_clock() {
    for (auto& shard : shards_) {
        post(*shard, [this, &shard = *shard] {
            const auto now = Clock::now();
            for (auto it = shard.operations.begin(); it != shard.operations.end();) {
                auto& op = it->second;
                std::vector<std::uint16_t> late;
                for (const auto& [correlation, session] : op.sessions) {
                    if (session.deadline <= now) {
                        late.push_back(correlation);
                    }
                }
                for (const auto correlation : late) {
                    auto& session = op.sessions.at(correlation);
                    spdlog::warn("aiotf: operation {}: gNB {} took too long{}",
                                 op.id,
                                 settings_.nodes.at(session.node).id.dump(),
                                 session.finished ? " to release its session" : "");
                    if (session.finished) {
                        drop(op, correlation);
                    } else {
                        finish(op, correlation, session, kUnspecified);
                    }
                }
                if (!late.empty()) {
                    tell(op);
                    save(op);
                }
                it = op.sessions.empty() ? shard.operations.erase(it) : std::next(it);
            }
        });
    }
}

} // namespace aiotf
