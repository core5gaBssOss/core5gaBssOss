#include "phone_orders.hpp"

#include <utility>

#include "places.hpp"

namespace seal {

using nlohmann::json;

tl::expected<std::vector<UserPhone>, Refusal> users_of(const ValServices& services,
                                                       const Groups& groups,
                                                       const std::string& caller,
                                                       const std::set<std::string>& of,
                                                       const Who& who) {
    std::vector<UserPhone> out;
    if (!who.group.empty()) {
        bool known = false;
        for (const auto& id : of) {
            for (const auto& [_, document] : groups.list(services, caller, who.group, id)) {
                known = true;
                for (const auto& member : document.value("members", json::array())) {
                    out.push_back(
                        {.user = member, .gpsi = gpsi_of(services, of, member).value_or("")});
                }
            }
        }
        if (!known) {
            return tl::make_unexpected(Refusal{.status = 404, .why = "no such group", .where = ""});
        }
    }
    for (const auto& user : who.users) {
        auto gpsi = gpsi_of(services, of, user);
        if (!gpsi.has_value()) {
            return tl::make_unexpected(Refusal{
                .status = 404, .why = "no phone of its services: " + user.dump(), .where = ""});
        }
        out.push_back({.user = user, .gpsi = *std::move(gpsi)});
    }
    return out;
}

tl::expected<std::set<std::string>, Refusal> phones_of(const ValServices& services,
                                                       const Groups& groups,
                                                       const std::string& caller,
                                                       const std::set<std::string>& of,
                                                       const Who& who) {
    const auto users = users_of(services, groups, caller, of, who);
    if (!users.has_value()) {
        return tl::make_unexpected(users.error());
    }
    std::set<std::string> out;
    for (const auto& user : *users) {
        if (!user.gpsi.empty()) {
            out.insert(user.gpsi);
        }
    }
    return out;
}

PhoneOrders::PhoneOrders(const json& kept)
    : phones_(kept.at("phones").get<std::map<std::string, std::string>>()),
      leaving_(kept.at("leaving").get<std::set<std::string>>()) {}

json PhoneOrders::to_json() const {
    return {{"phones", phones_}, {"leaving", leaving_}};
}

tl::expected<void, Refusal>
PhoneOrders::change(const std::set<std::string>& gpsis, const Order& order, const Cancel& cancel) {
    std::map<std::string, std::string> made;
    for (const auto& gpsi : gpsis) {
        if (phones_.contains(gpsi)) {
            continue;
        }
        auto uri = order(gpsi);
        if (!uri.has_value()) {
            for (const auto& [_, one] : made) {
                leaving_.insert(one);
            }
            cancel_leaving(cancel);
            return tl::make_unexpected(uri.error());
        }
        made[gpsi] = *std::move(uri);
    }
    phones_.merge(made);
    settle(gpsis, order, cancel); // who leaves
    return {};
}

bool PhoneOrders::settle(const std::set<std::string>& gpsis,
                         const Order& order,
                         const Cancel& cancel) {
    std::erase_if(phones_, [&](const auto& one) {
        if (gpsis.contains(one.first)) {
            return false;
        }
        leaving_.insert(one.second);
        return true;
    });
    bool done = true;
    for (const auto& gpsi : gpsis) {
        if (phones_.contains(gpsi)) {
            continue;
        }
        if (auto uri = order(gpsi)) {
            phones_[gpsi] = *std::move(uri);
        } else {
            done = false;
        }
    }
    cancel_leaving(cancel);
    return done && leaving_.empty();
}

void PhoneOrders::leave() {
    for (const auto& [_, uri] : phones_) {
        leaving_.insert(uri);
    }
    phones_.clear();
}

void PhoneOrders::take_over(const PhoneOrders& other) {
    leaving_.insert(other.leaving_.begin(), other.leaving_.end());
}

void PhoneOrders::cancel_leaving(const Cancel& cancel) {
    std::erase_if(leaving_, [&](const std::string& uri) { return cancel(uri); });
}

} // namespace seal
