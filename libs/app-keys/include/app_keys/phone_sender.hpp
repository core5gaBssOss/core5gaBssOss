#pragma once

// Documents to many devices at a time, and in order to each (ADR-0996).

#include "sbi_core/bounded_worker.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "app_keys/phone_caller.hpp"

namespace app_keys {

class PhoneSender {
public:
    // The key, its ID and the address of a device now; nothing: it is not registered, or has no
    // key.
    using Contact = std::function<std::optional<PhoneContext>(const std::string& gpsi)>;
    using Reply = tl::expected<std::string, std::string>; // the document, or what was wrong
    using Done = std::function<void(const Reply& reply)>;

    // Up to `lanes` devices at a time; each lane has room for `waiting` documents.
    PhoneSender(PhoneCaller::Config config,
                std::size_t lanes,
                std::size_t waiting,
                Contact contact);

    // `done` runs once: on the lane's thread, or on this one when the lane is full. With a `path`,
    // that instead of the one of the contact.
    void send(const std::string& gpsi,
              std::string document,
              Done done,
              PhoneCaller::Method method = PhoneCaller::Method::Post,
              std::string path = {});

    // Sends what waits and takes no more, so that what `done` uses may end.
    void stop();

private:
    const PhoneCaller caller_;
    const Contact contact_;
    std::vector<std::unique_ptr<sbi_core::BoundedWorker>> lanes_; // last: they use the others
};

} // namespace app_keys
