#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

// The PFCP requests that the UPF starts itself: the Session Reports. TS 29.244 6.4: each is held
// and sent again until its answer is there (ADR-0873), so usage measured while the SMF is away is
// charged when it is back.
namespace upf {

// ADR-0951: where the reports of a session go. TS 29.244 4.3.2: to the address that the CP function
// gave for it, in its F-SEID, which need not be the one its request came from. The port stays that
// of the request (8805 by the same clause; our SMF has another one, to run beside a UPF). An F-SEID
// address that cannot be the peer's (0.0.0.0, or loopback from another machine): the request's.
boost::asio::ip::udp::endpoint report_target(const boost::asio::ip::udp::endpoint& sender,
                                             const boost::asio::ip::address_v4& cp_f_seid);

class ReportSender {
public:
    using Endpoint = boost::asio::ip::udp::endpoint;

    // `t1` and `n1` of TS 29.244 6.4: the wait for an answer, and how often a request is repeated.
    ReportSender(std::chrono::milliseconds t1, unsigned n1);

    // `bytes` is one PFCP request with this sequence number.
    void send(const Endpoint& target, std::uint32_t sequence, std::vector<std::uint8_t> bytes);

    // Repeats at once what `target` has not answered: it has just started again.
    void repeat_for(const Endpoint& target);

    // Drops what `target` has not answered: its sessions have ended.
    void forget(const Endpoint& target);

    std::size_t unanswered() const;

private:
    using Clock = std::chrono::steady_clock;
    struct Request {
        Endpoint target;
        std::vector<std::uint8_t> bytes;
        Clock::time_point next;
        unsigned repeats = 0;
    };
    static constexpr std::size_t kMaxHeld = 65536;

    void transmit(const Endpoint& target, const std::vector<std::uint8_t>& bytes);
    void run(const std::stop_token& stop);
    void take_answer();
    void repeat_due();

    std::chrono::milliseconds t1_;
    unsigned n1_;
    boost::asio::io_context ioc_;
    boost::asio::ip::udp::socket socket_;
    mutable std::mutex mutex_;
    std::map<std::uint32_t, Request> held_; // by sequence number
    std::jthread worker_;                   // last: ends before what it uses
};

} // namespace upf
