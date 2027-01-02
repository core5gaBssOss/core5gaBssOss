#pragma once

#include <functional>
#include <memory>
#include <string>

#include "keys.hpp"
#include "own_users.hpp"
#include "place_routes.hpp"

namespace seal {

constexpr const char* kOwnUsers = "/ss-ipp/v1/configurations";
constexpr const char* kSetKey = "/ss-kpp/v1/request";
constexpr const char* kKeyRecords = "/ss-kir/v1/key-records";

// The identity and key management APIs, TS 29.549 7.6 and 7.8. The objects live as long as the
// server; `keys` is null when there is no key to encrypt with.
struct Identities {
    std::function<std::shared_ptr<const ValServices>()> services;  // with the users of OwnUsers
    std::function<std::shared_ptr<const ValServices>()> operators; // those of the operator only
    OwnUsers& users;
    std::function<void()> changed; // `users` is another than before
    Keys* keys;
};
void add_identity_routes(const Route& route, const std::string& self_base, Identities with);

} // namespace seal
