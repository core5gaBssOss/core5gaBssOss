#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "groups.hpp"
#include "val_services.hpp"

namespace seal {

// The phones that a request is about: the group `valGroupId`, the phones `valUes`, or the user
// `valTgtUe`. A user without a phone is a refusal, except in a group.
struct Who {
    std::string group;
    nlohmann::json users = nlohmann::json::array(); // ValTargetUe
};
struct UserPhone {
    nlohmann::json user; // ValTargetUe
    std::string gpsi;    // or empty, in a group only
};
tl::expected<std::vector<UserPhone>, Refusal> users_of(const ValServices& services,
                                                       const Groups& groups,
                                                       const std::string& caller,
                                                       const std::set<std::string>& of,
                                                       const Who& who);
tl::expected<std::set<std::string>, Refusal> phones_of(const ValServices& services,
                                                       const Groups& groups,
                                                       const std::string& caller,
                                                       const std::set<std::string>& of,
                                                       const Who& who);

// What is ordered at the core for each phone of a request.
class PhoneOrders {
public:
    using Order =
        std::function<tl::expected<std::string, Refusal>(const std::string& gpsi)>; // its URI
    using Cancel = std::function<bool(const std::string& uri)>; // true: it is gone

    PhoneOrders() = default;
    explicit PhoneOrders(const nlohmann::json& kept); // as to_json() made it
    nlohmann::json to_json() const;

    // An order for each of these phones, or no change and why. Who stays keeps its order, and who
    // leaves is cancelled.
    tl::expected<void, Refusal>
    change(const std::set<std::string>& gpsis, const Order& order, const Cancel& cancel);
    // As much of that as can be done now. True: nothing is left to do.
    bool settle(const std::set<std::string>& gpsis, const Order& order, const Cancel& cancel);
    // All are cancelled at the next settle().
    void leave();
    void take_over(const PhoneOrders& other); // what `other` still has to cancel

private:
    void cancel_leaving(const Cancel& cancel);

    std::map<std::string, std::string> phones_; // GPSI: URI at the core
    std::set<std::string> leaving_;             // URIs that have to be cancelled
};

} // namespace seal
