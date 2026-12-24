// UPF -- lets the N4 side wait for the packets that the datapath is working on (ADR-0883).
//
// A packet is matched to its rule first and counted after it was sent. When a rule and its URR are
// removed in between, the packet was delivered and is in nobody's final Usage Report. So the rule
// goes first; then wait() until each path has finished the packet it had; then the URR is read.
// The paths never wait.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

namespace upf {

class PacketsUnderWay {
public:
    // One thread each.
    enum class Path : std::uint8_t { Uplink, Downlink, Kernel };

    class Packet {
    public:
        explicit Packet(std::atomic<std::uint64_t>& count) : count_(count) { ++count_; }
        ~Packet() { ++count_; }
        Packet(const Packet&) = delete;
        Packet& operator=(const Packet&) = delete;

    private:
        std::atomic<std::uint64_t>& count_;
    };

    [[nodiscard]] Packet begin(Path path) {
        return Packet(counts_.at(static_cast<std::size_t>(path)));
    }

    // Until each path has finished the packet it has now. False after `longest`, so that a path
    // that hangs does not stop N4.
    bool wait(std::chrono::milliseconds longest = std::chrono::milliseconds(100)) const {
        const auto end = std::chrono::steady_clock::now() + longest;
        for (const auto& count : counts_) {
            const auto then = count.load();
            while (then % 2 == 1 && count.load() == then) { // odd: a packet is under way
                if (std::chrono::steady_clock::now() > end) {
                    return false;
                }
                std::this_thread::yield();
            }
        }
        return true;
    }

private:
    std::array<std::atomic<std::uint64_t>, 3> counts_{};
};

} // namespace upf
