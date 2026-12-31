#pragma once

// ADR-0981: Ambient IoT devices ("tags") and the reader of a gNB, simulated. The tags do what
// TS 24.369 clauses 5 and 6 and TS 33.369 5.2.2 and 5.3.2 say of a device, with nfs' own codec.

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <map>
#include <mutex>
#include <ngap_core/aiot.hpp>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "aiot/identity.hpp"
#include "aiot/keys.hpp"
#include "aiot/nas.hpp"
#include "ngap_test_gnb.hpp"

namespace nf_test {

namespace n2 = ngap::aiot;

struct Tag {
    aiot::Bytes id;
    aiot::Bytes root_key;
    aiot::Bytes memory = aiot::Bytes(32, 0);
    std::uint16_t reader = 1;
    bool names_itself = false; // sends its identifier: privacy protection is not used
    bool low_energy = false;   // for a write
    bool silent = false;       // does not answer a command
    bool disabled = false;
    aiot::Rand rand_d{};
    std::optional<aiot::CommandKeys> keys{};

    std::optional<aiot::Bytes> paged(const n2::Identification& whom, const aiot::Rand& rand_n) {
        if (disabled) {
            return std::nullopt;
        }
        if (whom.whom != n2::Identification::kAll) {
            const auto what = aiot::decode_identification({whom.octets, whom.count});
            if (!what.has_value()) {
                return std::nullopt;
            }
            if (const auto* one = std::get_if<aiot::PermanentId>(&*what)) {
                if (one->id != id) {
                    return std::nullopt;
                }
            } else if (const auto* some = std::get_if<aiot::Filter>(&*what)) {
                if (!aiot::matches(aiot::parse_filter(some->information).value(), id)) {
                    return std::nullopt;
                }
            } else {
                return std::nullopt;
            }
        }
        rand_d.fill(++last_rand);
        rand_d[0] = id.back();
        keys = aiot::command_keys(aiot::session_key(root_key, rand_n, rand_d));
        aiot::nas::InventoryReport report{
            rand_d, aiot::response(root_key, rand_n, rand_d, id), std::nullopt};
        if (names_itself) {
            report.device_id = id;
        }
        return aiot::nas::encode(report);
    }
    // Nothing when it is discarded, or the tag is silent.
    std::optional<aiot::Bytes> commanded(const aiot::Bytes& nas) {
        using namespace aiot::nas;
        const auto command = unprotect(nas, *keys, Direction::ToDevice);
        if (!command.has_value() || silent) {
            return std::nullopt;
        }
        const auto answer = [&](const Protected& message) {
            return protect(message, *keys, command->ciphered, Direction::FromDevice);
        };
        if (const auto* read = std::get_if<ReadCommand>(&command->message)) {
            const auto end = std::size_t{read->offset} + read->length;
            if (end > memory.size()) {
                return answer(ReadReject{Cause::InvalidParameters, std::nullopt});
            }
            return answer(ReadComplete{
                {memory.begin() + read->offset, memory.begin() + static_cast<long>(end)},
                std::nullopt});
        }
        if (const auto* write = std::get_if<WriteCommand>(&command->message)) {
            if (low_energy) {
                return answer(WriteReject{Cause::LowEnergy, std::nullopt});
            }
            if (write->offset + write->data.size() > memory.size()) {
                return answer(WriteReject{Cause::InvalidParameters, std::nullopt});
            }
            std::ranges::copy(write->data, memory.begin() + write->offset);
            return answer(WriteComplete{});
        }
        disabled = true;
        return answer(DisableComplete{});
    }

    std::uint8_t last_rand = 0;
};

// A gNB with readers, on its own thread.
class TagReader {
public:
    explicit TagReader(std::uint32_t gnb_id) : gnb_{{"999", "70"}, gnb_id, 32} {}
    ~TagReader() { stop(); }
    TagReader(const TagReader&) = delete;
    TagReader& operator=(const TagReader&) = delete;

    bool start(std::vector<Tag> here) {
        tags = std::move(here);
        if (!socket_.connect("127.0.0.5", 38412) || !socket_.ng_setup(gnb_.value, 1)) {
            return false;
        }
        thread_ = std::thread([this] { run(); });
        return true;
    }
    // Only once the AMF has ended.
    void stop() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    void send(n2::Message message) { socket_.send_raw(n2::encode(message)); }

    std::vector<n2::Message> taken() {
        const std::lock_guard lock(mutex_);
        return taken_;
    }
    std::size_t count(n2::Kind kind) {
        const std::lock_guard lock(mutex_);
        return static_cast<std::size_t>(
            std::ranges::count(taken_, kind, [](const auto& m) { return m.kind; }));
    }

    std::vector<Tag> tags;
    std::atomic<bool> refuses = false;     // the inventory
    std::atomic<bool> completes = true;    // says when the inventory is complete
    std::atomic<bool> hears_twice = false; // every tag, with reader 2, too
    std::atomic<bool> holds = false;       // the answers to commands, until let_go()

    void let_go() {
        holds = false;
        const std::lock_guard lock(mutex_);
        for (const auto& [message, nas] : held_) {
            answer(message,
                   n2::Kind::CommandResponse,
                   n2::CommandResponse{message.correlation, message.device.value(), nas});
        }
        held_.clear();
    }

private:
    void answer(const n2::Message& to, n2::Kind kind, const n2::Transfer& transfer) {
        n2::Message out{
            kind, to.aiotf, to.correlation, {}, {}, n2::encode_transfer(kind, transfer)};
        if (kind == n2::Kind::CommandResponse || kind == n2::Kind::CommandFailure) {
            out.device = to.device;
        }
        if (const auto* because = std::get_if<n2::Because>(&transfer);
            because != nullptr && kind != n2::Kind::SessionReleaseRequest) {
            out.cause = because->cause;
        }
        send(out);
    }
    void run() {
        for (;;) {
            const auto bytes = socket_.receive_raw();
            if (bytes.empty()) {
                return;
            }
            const auto message = n2::read(bytes);
            if (!message.has_value()) {
                continue;
            }
            {
                const std::lock_guard lock(mutex_);
                taken_.push_back(*message);
            }
            const auto transfer = n2::read_transfer(message->kind, message->transfer);
            if (!transfer.has_value()) {
                continue;
            }
            if (const auto* inventory = std::get_if<n2::InventoryRequest>(&*transfer)) {
                page(*message, *inventory);
            } else if (const auto* command = std::get_if<n2::CommandRequest>(&*transfer)) {
                const auto nas = tags.at(command->device - 1).commanded(command->nas);
                if (nas.has_value() && holds) {
                    const std::lock_guard lock(mutex_);
                    held_.emplace_back(*message, *nas);
                } else if (nas.has_value()) {
                    answer(*message,
                           n2::Kind::CommandResponse,
                           n2::CommandResponse{message->correlation, command->device, *nas});
                }
            } else if (message->kind == n2::Kind::SessionReleaseCommand) {
                answer(*message, n2::Kind::SessionReleaseComplete, n2::Done{message->correlation});
            }
        }
    }
    void page(const n2::Message& message, const n2::InventoryRequest& inventory) {
        if (refuses) {
            answer(message,
                   n2::Kind::InventoryFailure,
                   n2::Because{message.correlation, std::nullopt, {n2::Cause::kRadioNetwork, 0}});
            return;
        }
        answer(message, n2::Kind::InventoryResponse, n2::Done{message.correlation});
        n2::InventoryReport report{message.correlation, gnb_, {}, completes};
        aiot::Rand rand_n{};
        std::ranges::copy(inventory.rand_n, rand_n.begin());
        std::map<std::uint16_t, n2::InventoryReport::OfReader> readers;
        const auto asked = [&](std::uint16_t reader) {
            return (inventory.readers.empty() && inventory.areas.empty()) ||
                   std::ranges::find(inventory.readers, n2::Reader{gnb_, reader}) !=
                       inventory.readers.end();
        };
        for (std::size_t i = 0; i < tags.size(); ++i) {
            if (!asked(tags[i].reader)) {
                continue;
            }
            const auto nas = tags[i].paged(inventory.whom, rand_n);
            if (!nas.has_value()) {
                continue;
            }
            const n2::InventoryReport::Device entry{
                *nas,
                inventory.command_follows ? std::optional(static_cast<std::uint32_t>(i + 1))
                                          : std::nullopt};
            readers[tags[i].reader].devices.push_back(entry);
            if (hears_twice) {
                readers[2].devices.push_back(entry);
            }
        }
        for (auto& [index, of_reader] : readers) {
            of_reader.index = index;
            report.readers.push_back(of_reader);
        }
        answer(message, n2::Kind::InventoryReport, report);
    }

    const n2::GnbId gnb_;
    NgapTestGnb socket_;
    std::mutex mutex_;
    std::vector<n2::Message> taken_;
    std::vector<std::pair<n2::Message, aiot::Bytes>> held_;
    std::thread thread_;
};

} // namespace nf_test
