#include "exchange.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>

#include "TS29538_MSGG_L3GDelivery_grp.hpp"

namespace msgin5g {

using nlohmann::json;
using Type = sbi_gen::AddressType;
using Status = sbi_gen::DeliveryStatus_MSGS_MSGDelivery;

namespace {

std::string kind_of(const json& address) {
    return address.at("addrType").get<std::string>();
}
std::string id_of(const json& address) {
    return address.at("addr").get<std::string>();
}

json ack(const json& message, const std::string& status = "", const std::string& why = "") {
    json out{{"oriAddr", message.at("oriAddr")}, {"msgId", message.at("msgId")}};
    if (!status.empty()) {
        out["status"] = status;
    }
    if (!why.empty()) {
        out["failureCause"] = why;
    }
    return out;
}

// The attributes of `message` that `schema` has (TS 29.538 6.2.2, 6.3.2, 6.4.2).
json only(const json& message, std::initializer_list<const char*> names) {
    json out = json::object();
    for (const auto* name : names) {
        if (const auto it = message.find(name); it != message.end()) {
            out[name] = *it;
        }
    }
    return out;
}

json for_gateway(const json& message) {
    return only(message,
                {"oriAddr",
                 "destAddr",
                 "appId",
                 "msgId",
                 "delivStReqInd",
                 "payload",
                 "segInd",
                 "segParams"});
}

} // namespace

Exchange::Exchange(nf_config::StateMap& state, Settings settings, Peers peers)
    : state_(state), settings_(settings), peers_(std::move(peers)) {
    for (const auto& [id, text] : state_.load()) {
        const auto kept = json::parse(text);
        Item item{.message = kept.at("message"),
                  .to = kept.at("to"),
                  .report = kept.at("report"),
                  .from_server = kept.at("from_server"),
                  .repeat = kept.at("repeat"),
                  .until = Clock::from_time_t(kept.at("until").get<std::time_t>()),
                  .next = Clock::now()};
        due_.emplace(item.next, id);
        items_.emplace(id, std::move(item));
    }
    for (std::size_t i = 0; i < settings_.workers; ++i) {
        workers_.emplace_back([this](const std::stop_token& stop) { run(stop); });
    }
}

json Exchange::stored(const Item& item) {
    return {{"message", item.message},
            {"to", item.to},
            {"report", item.report},
            {"from_server", item.from_server},
            {"repeat", item.repeat},
            {"until", Clock::to_time_t(item.until)}};
}

std::size_t Exchange::kept() const {
    const std::scoped_lock lock(mutex_);
    return items_.size();
}

Exchange::Attempt Exchange::post(const std::string& url, const json& body) const {
    const auto status = peers_.post(url, body);
    if (!status) {
        spdlog::info("msgin5g: {} cannot be reached: {}", url, status.error());
        return {Result::Later, "the recipient cannot be reached"};
    }
    if (*status >= 200 && *status < 300) {
        return {Result::Taken, ""};
    }
    const auto why = "the recipient answers " + std::to_string(*status);
    return {*status >= 500 || *status == 429 || *status == 408 ? Result::Later : Result::Never,
            why};
}

Exchange::Attempt Exchange::to_application(const Item& item) const {
    const auto registered = peers_.registered(id_of(item.to));
    if (!registered) {
        return {Result::Later, "the application is not registered"};
    }
    if (registered->target_uri.empty()) {
        return {Result::Never, "the application takes no messages"};
    }
    // TS 29.538 table 8.1.5.2.2-1: messages and reports go to targetUri. It names no type for
    // them; they have the one in which the server gets them.
    auto body = item.message;
    body.erase("notiUrl");
    if (!item.report) {
        body["destAddr"] = item.to;
    }
    return post(registered->target_uri, body);
}

Exchange::Attempt Exchange::attempt(const Item& item) const {
    const auto directory = peers_.directory();
    const auto kind = kind_of(item.to);
    const auto id = id_of(item.to);
    if (kind == Type::AS && directory->applications.contains(id)) {
        return to_application(item);
    }
    if (kind == Type::BC) {
        if (directory->broadcast_base_url.empty() || item.report) {
            return {Result::Never, "there is no broadcast here"};
        }
        auto body = for_gateway(item.message);
        if (item.message.contains("priority")) {
            body["priority"] = item.message.at("priority");
        }
        return post(directory->broadcast_base_url + "/msgg-bgdelivery/v1/deliver-message", body);
    }
    const auto* network = directory->network_of(id);
    if (network == nullptr || (kind == Type::AS && network->kind != Network::Kind::Server)) {
        return {Result::Never, "nobody knows the recipient"};
    }
    const std::string what = item.report ? "deliver-report" : "deliver-message";
    auto body = item.report ? item.message : for_gateway(item.message);
    if (!item.report) {
        body["destAddr"] = item.to;
    }
    switch (network->kind) {
        case Network::Kind::Legacy3gpp:
            return post(network->base_url + "/msgg-l3gdelivery/v1/" + what, body);
        case Network::Kind::Non3gpp:
            return post(network->base_url + "/msgg-n3gdelivery/v1/" + what, body);
        case Network::Kind::Server:
            break;
    }
    if (item.from_server) {
        return {Result::Never, "the recipient is not at home here"};
    }
    if (item.report) {
        return post(network->base_url + "/msgs-msgdelivery/v1/deliver-report", body);
    }
    body["stoAndFwInd"] = item.message.at("stoAndFwInd");
    if (item.message.contains("stoAndFwParams")) {
        body["stoAndFwParams"] = item.message.at("stoAndFwParams");
    }
    return post(network->base_url + "/msgs-msgdelivery/v1/deliver-ue-message", body);
}

bool Exchange::keep(Item item) {
    const auto id = sbi_core::generate_uuid_v4();
    {
        const std::scoped_lock lock(mutex_);
        if (items_.size() >= settings_.most) {
            return false;
        }
        state_.put(id, stored(item).dump());
        due_.emplace(item.next, id);
        items_.emplace(id, std::move(item));
    }
    wake_.notify_one();
    return true;
}

// 8.3.6 and 8.3.7: the sender hears that its message is discarded.
void Exchange::give_up(const Item& item, const std::string& why) {
    peers_.count(kind_of(item.to), "failed");
    if (item.report) {
        return;
    }
    if (const auto url = item.message.value("notiUrl", ""); url.starts_with("https://")) {
        static_cast<void>(post(url, ack(item.message, Status::DELY_FAILED, why)));
    }
    if (item.message.value("delivStReqInd", false)) {
        const auto now = Clock::now();
        static_cast<void>(
            keep({.message = {{"oriAddr", item.to},
                              {"destAddr", item.message.at("oriAddr")},
                              {"msgId", item.message.at("msgId")},
                              {"delivSt", sbi_gen::ReportDeliveryStatus::REPT_DELY_FAILED},
                              {"failureCause", why}},
                  .to = item.message.at("oriAddr"),
                  .report = true,
                  .from_server = item.from_server,
                  .repeat = true,
                  .until = now + settings_.longest,
                  .next = now}));
    }
}

json Exchange::take_one(Item item) {
    const auto first = attempt(item);
    const auto kind = kind_of(item.to);
    if (first.result == Result::Taken) {
        peers_.count(kind, "delivered");
        return ack(item.message);
    }
    if (first.result == Result::Later && item.repeat) {
        item.next = std::min(Clock::now() + settings_.retry, item.until);
        const auto message = item.message;
        if (keep(std::move(item))) {
            peers_.count(kind, "stored");
            return ack(message, Status::DELY_STORED);
        }
        peers_.count(kind, "failed");
        return ack(message, Status::DELY_FAILED, "too many messages wait");
    }
    peers_.count(kind, "failed");
    return ack(item.message, Status::DELY_FAILED, first.why);
}

json Exchange::take(const json& message, bool from_server) {
    const auto name = kind_of(message.at("oriAddr")) + " " + id_of(message.at("oriAddr")) + "\n" +
                      message.at("msgId").get<std::string>() + "\n" +
                      message.value("segParams", json::object()).dump();
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = answered_.find(name); it != answered_.end()) {
            return it->second; // it came again, because the answer was lost
        }
    }
    const auto now = Clock::now();
    auto until = now + settings_.longest;
    if (const auto params = message.value("stoAndFwParams", json::object());
        params.contains("exprTime")) {
        const auto wanted = sbi_core::parse_rfc3339(params.at("exprTime").get<std::string>());
        if (!wanted) {
            return ack(message, Status::DELY_FAILED, "exprTime is not a date and time");
        }
        until = std::min(until, *wanted);
    }
    Item item{.message = message,
              .to = message.at("destAddr"),
              .report = false,
              .from_server = from_server,
              .repeat = message.at("stoAndFwInd").get<bool>(),
              .until = until,
              .next = now};
    const auto& to = message.at("destAddr");
    const auto kind = kind_of(to);
    json answer;
    if (kind != Type::GROUP && kind != Type::TOPIC) {
        answer = take_one(item);
    } else {
        std::vector<json> recipients;
        if (kind == Type::TOPIC) {
            recipients = peers_.subscribers(id_of(to));
        } else {
            const auto members = peers_.group(id_of(to));
            if (!members) {
                return ack(message, Status::DELY_FAILED, members.error());
            }
            const auto directory = peers_.directory();
            for (const auto& id : *members) {
                recipients.push_back(
                    {{"addrType", directory->applications.contains(id) ? Type::AS : Type::UE},
                     {"addr", id}});
            }
        }
        std::erase(recipients, message.at("oriAddr")); // nobody hears their own message
        if (recipients.empty()) {
            return ack(message, Status::DELY_FAILED, "nobody is there to get it");
        }
        if (recipients.size() > settings_.most_recipients) {
            return ack(message, Status::DELY_FAILED, "too many recipients");
        }
        std::size_t kept = 0;
        for (const auto& recipient : recipients) {
            item.to = recipient;
            kept += keep(item) ? 1 : 0;
        }
        answer = kept == recipients.size()
                     ? ack(message)
                     : ack(message,
                           Status::DELY_FAILED,
                           "too many messages wait: " + std::to_string(kept) + " of " +
                               std::to_string(recipients.size()) + " recipients get it");
        if (kept == 0) {
            return answer;
        }
    }
    if (answer.value("status", "") == Status::DELY_FAILED && kind != Type::GROUP &&
        kind != Type::TOPIC) {
        return answer; // its sender may try again
    }
    const std::scoped_lock lock(mutex_);
    if (answered_.emplace(name, answer).second) {
        order_.push_back(name);
        if (order_.size() > settings_.most_remembered) {
            answered_.erase(order_.front());
            order_.pop_front();
        }
    }
    return answer;
}

json Exchange::take_report(const json& report, bool from_server) {
    const auto now = Clock::now();
    return take_one({.message = report,
                     .to = report.at("destAddr"),
                     .report = true,
                     .from_server = from_server,
                     .repeat = true,
                     .until = now + settings_.longest,
                     .next = now});
}

void Exchange::wake(const std::string& service_id) {
    {
        const std::scoped_lock lock(mutex_);
        silent_.erase(service_id);
        const auto now = Clock::now();
        for (auto& [id, item] : items_) {
            if (id_of(item.to) == service_id && due_.erase({item.next, id}) > 0) {
                item.next = now;
                due_.emplace(now, id);
            }
        }
    }
    wake_.notify_all();
}

void Exchange::run(const std::stop_token& stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        if (due_.empty()) {
            wake_.wait(lock, stop, [this] { return !due_.empty(); });
            continue;
        }
        const auto [at, id] = *due_.begin();
        const auto now = Clock::now();
        if (at > now) {
            wake_.wait_until(
                lock, stop, at, [&] { return due_.empty() || due_.begin()->first < at; });
            continue;
        }
        due_.erase(due_.begin());
        auto& item = items_.at(id);
        const auto recipient = id_of(item.to);
        // Who did not answer a moment ago does not hold up the messages of others.
        if (const auto quiet = silent_.find(recipient); quiet != silent_.end()) {
            if (quiet->second > now && item.until > now) {
                item.next = std::min(quiet->second, item.until);
                due_.emplace(item.next, id);
                continue;
            }
            silent_.erase(quiet);
        }
        const auto work = item;
        lock.unlock();
        auto done = attempt(work);
        const bool over = !work.repeat || Clock::now() >= work.until;
        if (done.result == Result::Taken) {
            peers_.count(kind_of(work.to), "delivered");
        } else if (done.result == Result::Never || over) {
            give_up(work, done.why);
        }
        lock.lock();
        if (done.result == Result::Later && !over) {
            const auto next = Clock::now() + settings_.retry;
            silent_.insert_or_assign(recipient, next);
            auto& again = items_.at(id);
            again.next = std::min(next, again.until);
            due_.emplace(again.next, id);
        } else {
            items_.erase(id);
            state_.remove(id);
            silent_.erase(recipient);
        }
    }
}

} // namespace msgin5g
