#include "app_keys/phone_sender.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace app_keys {

PhoneSender::PhoneSender(PhoneCaller::Config config,
                         std::size_t lanes,
                         std::size_t waiting,
                         Contact contact)
    : caller_(std::move(config)), contact_(std::move(contact)) {
    for (std::size_t i = 0; i < std::max<std::size_t>(lanes, 1); ++i) {
        lanes_.push_back(std::make_unique<sbi_core::BoundedWorker>(waiting));
    }
}

void PhoneSender::send(const std::string& gpsi,
                       std::string document,
                       Done done,
                       PhoneCaller::Method method,
                       std::string path) {
    auto& lane = *lanes_[std::hash<std::string>{}(gpsi) % lanes_.size()];
    const bool taken = lane.try_post(
        [this, gpsi, document = std::move(document), done, method, path = std::move(path)] {
            Reply reply = tl::make_unexpected(std::string("the device is not registered"));
            try {
                if (auto phone = contact_(gpsi)) {
                    if (!path.empty()) {
                        phone->path = path;
                    }
                    reply = caller_.post(*phone, document, method);
                }
            } catch (const std::exception& e) {
                reply = tl::make_unexpected(std::string(e.what()));
            }
            if (!reply.has_value()) {
                spdlog::info("a message to a device was not delivered: {}", reply.error());
            }
            done(reply);
        });
    if (!taken) {
        spdlog::warn("too many messages wait for the devices, one is lost");
        done(tl::make_unexpected(std::string("too many messages wait")));
    }
}

void PhoneSender::stop() {
    for (auto& lane : lanes_) {
        lane->stop();
    }
}

} // namespace app_keys
