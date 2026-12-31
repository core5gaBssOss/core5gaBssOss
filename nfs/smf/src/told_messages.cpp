#include "told_messages.hpp"

#include "sbi_core/told_parameters.hpp"

#include <spdlog/spdlog.h>

#include <iterator>
#include <utility>

#include "pfcp_core/pfcp_json.hpp"

namespace smf {

namespace {
constexpr const char* kProtocol = "PFCP";
// A session has its customer a moment after its first answer. One that never gets any, such as that
// of an uplink classifier, is pushed out by later ones.
constexpr std::size_t kMostWaiting = 1000;
} // namespace

void ToldMessages::start(Told told, Who who) {
    const std::lock_guard lock(mutex_);
    told_ = std::move(told);
    who_ = std::move(who);
}

void ToldMessages::message(pfcp_core::MessageType type,
                           const std::vector<std::uint8_t>& ies,
                           std::optional<std::uint64_t> cp_seid) {
    try {
        Told ask;
        Who who;
        {
            const std::lock_guard lock(mutex_);
            ask = told_;
            who = who_;
        }
        const auto told = ask ? ask() : nullptr;
        if (told == nullptr || !told->wants(kProtocol)) {
            return; // the usual case costs nothing
        }
        const auto name = pfcp_core::message_name(type);
        if (!told->wants(kProtocol, name)) {
            return;
        }
        auto content = pfcp_core::message_json(ies);
        const auto supi = cp_seid.has_value() ? who(*cp_seid) : std::string{};
        if (!cp_seid.has_value() || !supi.empty()) {
            told->tell_message(kProtocol, name, content, supi);
            return;
        }
        {
            const std::lock_guard lock(mutex_);
            waiting_.push_back({*cp_seid, name, std::move(content)});
            if (waiting_.size() > kMostWaiting) {
                waiting_.pop_front();
            }
        }
        if (!who(*cp_seid).empty()) {
            is(*cp_seid); // it got its customer in this moment
        }
    } catch (const std::exception& e) {
        spdlog::warn("smf: parameters of a PFCP message are not told: {}", e.what());
    }
}

void ToldMessages::is(std::uint64_t cp_seid) {
    try {
        std::vector<Waiting> ready;
        Told ask;
        Who who;
        {
            const std::lock_guard lock(mutex_);
            for (auto it = waiting_.begin(); it != waiting_.end();) {
                if (it->cp_seid == cp_seid) {
                    ready.push_back(std::move(*it));
                    it = waiting_.erase(it);
                } else {
                    ++it;
                }
            }
            if (ready.empty()) {
                return;
            }
            ask = told_;
            who = who_;
        }
        const auto told = ask();
        const auto supi = who(cp_seid);
        for (const auto& one : ready) {
            if (told != nullptr) {
                told->tell_message(kProtocol, one.name, one.content, supi);
            }
        }
    } catch (const std::exception& e) {
        spdlog::warn("smf: parameters of a PFCP message are not told: {}", e.what());
    }
}

} // namespace smf
