#include "report_sender.hpp"

#include <spdlog/spdlog.h>

#include <array>
#include <poll.h>

#include "pfcp_core/common_ies.hpp"
#include "pfcp_core/header.hpp"
#include "pfcp_core/ie.hpp"

namespace upf {

boost::asio::ip::udp::endpoint report_target(const boost::asio::ip::udp::endpoint& sender,
                                             const boost::asio::ip::address_v4& cp_f_seid) {
    if (cp_f_seid.is_unspecified() ||
        (cp_f_seid.is_loopback() && !sender.address().is_loopback())) {
        return sender;
    }
    return {cp_f_seid, sender.port()};
}

ReportSender::ReportSender(std::chrono::milliseconds t1, unsigned n1)
    : t1_(t1), n1_(n1), socket_(ioc_, Endpoint(boost::asio::ip::udp::v4(), 0)),
      worker_([this](const std::stop_token& stop) { run(stop); }) {}

void ReportSender::send(const Endpoint& target,
                        std::uint32_t sequence,
                        std::vector<std::uint8_t> bytes) {
    const std::lock_guard lock(mutex_);
    transmit(target, bytes);
    if (held_.size() >= kMaxHeld) {
        spdlog::error("upf: {} Session Reports are unanswered, this one is not repeated",
                      held_.size());
        return;
    }
    held_.insert_or_assign(sequence, Request{target, std::move(bytes), Clock::now() + t1_, 0});
}

void ReportSender::repeat_for(const Endpoint& target) {
    const std::lock_guard lock(mutex_);
    for (auto& [sequence, request] : held_) {
        if (request.target == target) {
            transmit(target, request.bytes);
            request.next = Clock::now() + t1_;
        }
    }
}

void ReportSender::forget(const Endpoint& target) {
    const std::lock_guard lock(mutex_);
    std::erase_if(held_, [&target](const auto& entry) { return entry.second.target == target; });
}

std::size_t ReportSender::unanswered() const {
    const std::lock_guard lock(mutex_);
    return held_.size();
}

void ReportSender::transmit(const Endpoint& target, const std::vector<std::uint8_t>& bytes) {
    boost::system::error_code ec;
    socket_.send_to(boost::asio::buffer(bytes), target, 0, ec);
    if (ec) {
        spdlog::warn("upf: failed to send a PFCP Session Report to {}: {}",
                     target.address().to_string(),
                     ec.message());
    }
}

void ReportSender::run(const std::stop_token& stop) {
    pollfd readable{.fd = socket_.native_handle(), .events = POLLIN, .revents = 0};
    while (!stop.stop_requested()) {
        if (::poll(&readable, 1, 100) > 0) {
            take_answer();
        }
        repeat_due();
    }
}

void ReportSender::take_answer() {
    std::array<std::uint8_t, 2048> buffer{};
    Endpoint sender;
    boost::system::error_code ec;
    const auto size = socket_.receive_from(boost::asio::buffer(buffer), sender, MSG_DONTWAIT, ec);
    if (ec) {
        return; // also a "port unreachable": the SMF is away
    }
    const std::vector<std::uint8_t> message(buffer.begin(),
                                            buffer.begin() + static_cast<std::ptrdiff_t>(size));
    std::size_t offset = 0;
    std::uint16_t length = 0;
    const auto header = pfcp_core::decode_header(message, offset, length);
    if (!header.has_value() ||
        header->message_type != pfcp_core::MessageType::SessionReportResponse) {
        return;
    }
    {
        const std::lock_guard lock(mutex_);
        const auto it = held_.find(header->sequence_number);
        if (it == held_.end() || it->second.target != sender) {
            return; // a second answer, or not the one asked
        }
        held_.erase(it);
    }
    const auto ies = pfcp_core::decode_ies(std::vector<std::uint8_t>(
        message.begin() + static_cast<std::ptrdiff_t>(offset), message.end()));
    const auto* cause_ie =
        ies.has_value()
            ? pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::Cause))
            : nullptr;
    const auto cause =
        cause_ie != nullptr ? pfcp_core::decode_cause(cause_ie->value) : std::nullopt;
    if (cause != pfcp_core::Cause::RequestAccepted) {
        spdlog::warn("upf: {} refused Session Report {} (cause {})",
                     sender.address().to_string(),
                     header->sequence_number,
                     cause.has_value() ? static_cast<int>(*cause) : -1);
    }
}

void ReportSender::repeat_due() {
    const auto now = Clock::now();
    const std::lock_guard lock(mutex_);
    for (auto it = held_.begin(); it != held_.end();) {
        auto& request = it->second;
        if (request.next > now) {
            ++it;
            continue;
        }
        if (request.repeats >= n1_) {
            spdlog::error("upf: {} has not answered Session Report {} in {} attempts, given up",
                          request.target.address().to_string(),
                          it->first,
                          n1_ + 1);
            it = held_.erase(it);
            continue;
        }
        ++request.repeats;
        request.next = now + t1_;
        transmit(request.target, request.bytes);
        ++it;
    }
}

} // namespace upf
