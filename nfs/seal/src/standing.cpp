#include "standing.hpp"

#include <spdlog/spdlog.h>

#include <cstdint>
#include <exception>
#include <utility>

namespace seal {

using nlohmann::json;

namespace {

Refusal gone() {
    return {.status = 404, .why = "no such resource", .where = ""};
}
std::int64_t in_seconds(Clock::time_point when) {
    return std::chrono::duration_cast<std::chrono::seconds>(when.time_since_epoch()).count();
}

} // namespace

Standing::Standing(nf_config::StateMap& state,
                   Settings settings,
                   Services services,
                   const Groups& groups,
                   StandingKind& kind)
    : settings_(settings), services_(std::move(services)), groups_(groups), kind_(kind),
      kept_(state, settings.most),
      settling_([this](const std::stop_token& stop) { settle_all(stop); }) {}

bool Standing::is_over(const json& kept) {
    return kept.at("over").get<bool>() || kept.at("until") <= in_seconds(Clock::now());
}

std::vector<Standing::Entry> Standing::all() const {
    std::vector<Entry> out;
    for (const auto& [id, kept] : kept_.all()) {
        if (!is_over(kept)) {
            out.push_back({.id = id,
                           .owner = kept.at("owner").get<std::string>(),
                           .content = kept.at("content"),
                           .notes = kept.value("notes", json())});
        }
    }
    return out;
}

void Standing::note(const std::string& id, json notes) {
    const std::lock_guard lock(changing_);
    if (auto kept = kept_.get(id)) {
        (*kept)["notes"] = std::move(notes);
        kept_.replace(id, *std::move(kept));
    }
}

tl::expected<std::set<std::string>, Refusal> Standing::phones(const std::string& caller,
                                                              const json& content) const {
    const auto services = services_();
    auto of = services_of(*services, caller);
    if (const auto one = kind_.service(content); !one.empty()) {
        of = of.contains(one) ? std::set{one} : std::set<std::string>{};
    }
    if (of.empty()) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "the caller does not act for this service", .where = ""});
    }
    return phones_of(*services, groups_, caller, of, kind_.who(content));
}

bool Standing::cancel_all(std::set<std::string>& agreements) {
    std::erase_if(agreements,
                  [&](const std::string& uri) { return uri.empty() || kind_.cancel(uri); });
    return agreements.empty();
}

tl::expected<Standing::Made, Refusal> Standing::create(const std::string& caller, json content) {
    if (auto wrong = kind_.check(content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto gpsis = phones(caller, content);
    if (!gpsis.has_value()) {
        return tl::make_unexpected(gpsis.error());
    }
    const std::lock_guard lock(changing_);
    // Its place first: nothing is ordered when the server is full.
    const auto id = kept_.add({{"owner", caller},
                               {"content", content},
                               {"until", 0},
                               {"orders", PhoneOrders{}.to_json()},
                               {"agreement", ""},
                               {"old", json::array()},
                               {"over", true}});
    if (!id.has_value()) {
        return tl::make_unexpected(
            Refusal{.status = 500, .why = "too many of them at the server", .where = ""});
    }
    const auto agreement = kind_.agree(content, gpsis->size());
    if (!agreement.has_value()) {
        kept_.remove(*id);
        return tl::make_unexpected(agreement.error());
    }
    PhoneOrders orders;
    const auto done = orders.change(
        *gpsis,
        [&](const std::string& gpsi) { return kind_.order(gpsi, content); },
        [&](const std::string& uri) { return kind_.cancel(uri); });
    kept_.replace(*id,
                  {{"owner", caller},
                   {"content", content},
                   {"until", in_seconds(kind_.until(content))},
                   {"orders", orders.to_json()},
                   {"agreement", *agreement},
                   {"old", json::array()},
                   {"over", !done.has_value()}}); // then it is cleaned up
    if (!done.has_value()) {
        settle(*id, *kept_.get(*id));
        return tl::make_unexpected(done.error());
    }
    return Made{.id = *id, .content = std::move(content)};
}

tl::expected<json, Refusal> Standing::read(const std::string& caller, const std::string& id) const {
    const auto kept = kept_.get(id);
    if (!kept.has_value() || is_over(*kept)) {
        return tl::make_unexpected(gone());
    }
    if (kept->at("owner") != caller) {
        return tl::make_unexpected(
            Refusal{.status = 403, .why = "it is another server's", .where = ""});
    }
    return kept->at("content");
}

tl::expected<json, Refusal>
Standing::change(const std::string& caller, const std::string& id, const Edit& edit) {
    const std::lock_guard lock(changing_);
    const auto before = read(caller, id);
    if (!before.has_value()) {
        return before;
    }
    auto content = edit(*before);
    if (auto wrong = kind_.check(content)) {
        return tl::make_unexpected(*std::move(wrong));
    }
    const auto gpsis = phones(caller, content);
    if (!gpsis.has_value()) {
        return tl::make_unexpected(gpsis.error());
    }
    auto kept = *kept_.get(id);
    const auto order = [&](const std::string& gpsi) { return kind_.order(gpsi, content); };
    const auto cancel = [&](const std::string& uri) { return kind_.cancel(uri); };
    auto old = kept.at("old").get<std::set<std::string>>();
    PhoneOrders orders(kept.at("orders"));
    std::optional<Refusal> refused;
    if (kind_.same(*before, content)) {
        const auto done = orders.change(*gpsis, order, cancel);
        if (!done.has_value()) {
            refused = done.error();
        }
    } else {
        const auto agreement = kind_.agree(content, gpsis->size());
        if (!agreement.has_value()) {
            return tl::make_unexpected(agreement.error());
        }
        PhoneOrders next;
        const auto done = next.change(*gpsis, order, cancel);
        if (done.has_value()) {
            orders.leave();
            next.take_over(orders);
            next.settle(*gpsis, order, cancel);
            orders = std::move(next);
            old.insert(kept.at("agreement").get<std::string>());
            kept["agreement"] = *agreement;
        } else {
            orders.take_over(next); // the present one stays
            old.insert(*agreement);
            refused = done.error();
        }
        cancel_all(old);
    }
    if (!refused.has_value()) {
        kept["content"] = content;
        kept["until"] = in_seconds(kind_.until(content));
        kept.erase("notes");
    }
    kept["orders"] = orders.to_json();
    kept["old"] = old;
    kept_.replace(id, std::move(kept));
    return refused.has_value() ? tl::expected<json, Refusal>(tl::make_unexpected(*refused))
                               : content;
}

tl::expected<void, Refusal> Standing::end(const std::string& caller, const std::string& id) {
    {
        const std::lock_guard lock(changing_);
        if (const auto before = read(caller, id); !before.has_value()) {
            return tl::make_unexpected(before.error());
        }
        auto kept = *kept_.get(id);
        kept["over"] = true;
        kept_.replace(id, std::move(kept));
    }
    look_soon();
    return {};
}

void Standing::look_soon() {
    {
        const std::lock_guard lock(waking_);
        look_ = true;
    }
    wake_.notify_all();
}

bool Standing::settle(const std::string& id, const json& kept) {
    const bool over = is_over(kept);
    const auto& content = kept.at("content");
    PhoneOrders orders(kept.at("orders"));
    auto old = kept.at("old").get<std::set<std::string>>();
    std::set<std::string> gpsis;
    if (!over) { // without its group or its user it is for nobody
        gpsis =
            phones(kept.at("owner").get<std::string>(), content).value_or(std::set<std::string>{});
    }
    bool done = orders.settle(
        gpsis,
        [&](const std::string& gpsi) { return kind_.order(gpsi, content); },
        [&](const std::string& uri) { return kind_.cancel(uri); });
    auto after = kept;
    if (over && done) { // the agreement goes after the phones that use it
        old.insert(kept.at("agreement").get<std::string>());
        after["agreement"] = "";
    }
    done = cancel_all(old) && done;
    if (over && done) {
        kept_.remove(id);
        return true;
    }
    after["orders"] = orders.to_json();
    after["old"] = old;
    if (after != kept) {
        kept_.replace(id, std::move(after));
    }
    return done;
}

void Standing::settle_all(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(waking_);
            wake_.wait_for(lock, stop, settings_.again, [this] { return look_; });
            look_ = false;
        }
        for (const auto& [id, _] : kept_.all()) {
            if (stop.stop_requested()) {
                return;
            }
            const std::lock_guard lock(changing_);
            const auto kept = kept_.get(id);
            if (!kept.has_value()) {
                continue;
            }
            try {
                if (!settle(id, *kept)) {
                    spdlog::warn("seal: the core did not do all of {}, it is tried again", id);
                }
            } catch (const std::exception& e) {
                spdlog::error("seal: {}: {}", id, e.what());
            }
        }
    }
}

} // namespace seal
