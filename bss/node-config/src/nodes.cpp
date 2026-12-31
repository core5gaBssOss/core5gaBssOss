#include "nodes.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

#include "nf_config/node_agent.hpp"
#include "settings_tables.hpp"

namespace node_config {

using nlohmann::json;

namespace {

const std::string kSettings = "/node-config/v1/settings/";
const std::string kState = "/node-config/v1/state/";
const std::string kRestart = "/node-config/v1/restart/";

constexpr std::int64_t kLostAfterMs = 35'000;       // three reports missed
constexpr std::int64_t kForgetAfterMs = 86'400'000; // a lost instance is shown for a day

std::string text(const json& body, const char* key) {
    const auto it = body.find(key);
    if (it == body.end() || !it->is_string() || it->get_ref<const std::string&>().empty()) {
        throw Refused(400, std::string(key) + ": required");
    }
    const auto& value = it->get_ref<const std::string&>();
    if (value.size() > 200 || value.find('/') != std::string::npos) {
        throw Refused(400, std::string(key) + ": at most 200 characters, without '/'");
    }
    return value;
}

void collect(const json& from, const json& to, const json& path, json& out) {
    for (const auto& [key, value] : to.items()) {
        auto here = path;
        here.push_back(key);
        const auto before = from.find(key);
        if (before != from.end() && before->is_object() && value.is_object()) {
            collect(*before, value, here, out);
        } else if (before == from.end() || *before != value) {
            out.push_back({{"path", here}, {"value", value}});
        }
    }
    for (const auto& [key, value] : from.items()) {
        if (!to.contains(key)) {
            auto here = path;
            here.push_back(key);
            out.push_back({{"path", here}});
        }
    }
}

} // namespace

json changes_between(const json& from, const json& to) {
    auto out = json::array();
    collect(from, to, json::array(), out);
    return out;
}

json with_changes(json initial, const json& changes) {
    for (const auto& change : changes) {
        const auto& path = change.at("path");
        auto* at = &initial;
        for (std::size_t i = 0; at != nullptr && i + 1 < path.size(); ++i) {
            const auto next = at->is_object() ? at->find(path[i].get<std::string>()) : at->end();
            at = at->is_object() && next != at->end() ? &*next : nullptr;
        }
        if (at == nullptr || !at->is_object()) {
            continue;
        }
        const auto key = path.back().get<std::string>();
        if (change.contains("value")) {
            (*at)[key] = change.at("value");
        } else {
            at->erase(key);
        }
    }
    return initial;
}

Nodes::Nodes(KeyValueStore& store, aka_crypto::KeyRing ring, Clock clock, SettingsTables* tables)
    : store_(store), ring_(std::move(ring)), clock_(std::move(clock)), tables_(tables) {}

json Nodes::opened(const std::string& node, const std::string& sealed_text) const {
    const auto envelope = json::parse(sealed_text);
    const auto plain = ring_.open(envelope.at("key").get<std::string>(),
                                  envelope.at("sealed").get<std::string>(),
                                  kSettings + node);
    if (!plain) {
        throw std::runtime_error("the settings of " + node +
                                 " do not open with any key of the key file");
    }
    return json::parse(*plain);
}

std::string Nodes::sealed(const std::string& node, const json& content) const {
    const auto hex = ring_.seal(content.dump(), kSettings + node);
    if (!hex) {
        throw std::runtime_error("the settings of " + node + " could not be sealed");
    }
    return json{{"key", ring_.current()}, {"sealed", *hex}}.dump();
}

std::optional<Nodes::Document> Nodes::read(const std::string& node) {
    const auto entry = store_.get(kSettings + node);
    if (!entry) {
        return std::nullopt;
    }
    return Document{opened(node, entry->value), entry->revision};
}

json Nodes::start(const std::string& node, const json& body) {
    const auto component = text(body, "component");
    const auto instance = text(body, "instance");
    const auto host = text(body, "host");
    if (!body.contains("initial") || !body.at("initial").is_object()) {
        throw Refused(400, "initial: required");
    }
    const auto& initial = body.at("initial");
    json content;
    for (int attempt = 0;; ++attempt) {
        const auto before = read(node);
        content = before ? before->content
                         : json{{"version", 0}, {"changes", json::array()}, {"by", ""}, {"at", 0}};
        if (!before && tables_ != nullptr && SettingsTables::has(component)) {
            // etcd was lost: the operators' changes are in PostgreSQL.
            try {
                if (const auto kept = tables_->changes(node);
                    kept && kept->at("component") == component) {
                    content.update(*kept);
                }
            } catch (const StoreUnavailable& e) {
                spdlog::warn(
                    "node-config: {} starts without what PostgreSQL has: {}", node, e.what());
            }
        }
        if (before && content.at("initial") == initial && content.at("component") == component) {
            break;
        }
        content["component"] = component;
        content["initial"] = initial;
        if (store_.put_if(kSettings + node, sealed(node, content), before ? before->revision : 0)) {
            break;
        }
        if (attempt == 20) {
            throw StoreUnavailable("the settings of " + node + " keep changing");
        }
    }
    const auto now = clock_();
    for (const auto& [key, entry] : store_.list(kState + node + "/")) {
        const auto state = json::parse(entry.value);
        if (state.value("host", "") == host &&
            now - state.value("seen", std::int64_t{0}) > kLostAfterMs) {
            store_.remove(key); // this start takes its place
        }
    }
    store_.put(
        kState + node + "/" + instance,
        json{{"host", host}, {"started", now}, {"seen", now}, {"version", content.at("version")}}
            .dump());
    return {{"version", content.at("version")},
            {"settings", with_changes(initial, content.at("changes"))}};
}

json Nodes::report(const std::string& node, const json& body) {
    const auto instance = text(body, "instance");
    const auto key = kState + node + "/" + instance;
    const auto now = clock_();
    auto states = store_.list(kState + node + "/");
    auto state = json{{"started", now}};
    if (const auto it = states.find(key); it != states.end()) {
        state = json::parse(it->second.value);
    }
    state["host"] = text(body, "host");
    state["seen"] = now;
    for (const auto* field :
         {"version", "fromEnvironment", "answers", "databases", "live", "waiting", "refused"}) {
        if (body.contains(field)) {
            state[field] = body.at(field);
        }
    }
    store_.put(key, state.dump());
    states[key].value = state.dump();

    // One instance after the other: the first that is older than the request, and only while as
    // many run as when it was made. An instance that does not come back leaves the others running.
    auto out = json{{"restart", false}};
    // ADR-1029: the settings that it has not seen yet.
    if (const auto seen = body.find("seen"); seen != body.end() && seen->is_number_integer()) {
        const auto document = read(node);
        if (document && document->content.at("version") != *seen) {
            const auto& c = document->content;
            out["version"] = c.at("version");
            out["settings"] = with_changes(c.at("initial"), c.at("changes"));
        }
    }
    const auto asked = store_.get(kRestart + node);
    if (!asked) {
        return out;
    }
    const auto request = json::parse(asked->value);
    const auto since = request.at("at").get<std::int64_t>();
    std::size_t running = 0;
    std::string next;
    for (const auto& [name, entry] : states) {
        const auto one = json::parse(entry.value);
        if (now - one.value("seen", std::int64_t{0}) > kLostAfterMs) {
            continue;
        }
        ++running;
        if (next.empty() && one.value("started", std::int64_t{0}) <= since) {
            next = name;
        }
    }
    if (next.empty()) {
        store_.remove(kRestart + node);
    }
    out["restart"] = next == key && running >= request.at("running").get<std::size_t>();
    return out;
}

void Nodes::stopped(const std::string& node, const json& body) {
    store_.remove(kState + node + "/" + text(body, "instance"));
}

json Nodes::instances(const std::map<std::string, Entry>& states, const std::string& node) const {
    const auto prefix = kState + node + "/";
    const auto now = clock_();
    auto out = json::array();
    for (auto it = states.lower_bound(prefix); it != states.end() && it->first.starts_with(prefix);
         ++it) {
        auto state = json::parse(it->second.value);
        const auto silent = now - state.value("seen", std::int64_t{0});
        if (silent > kForgetAfterMs) {
            continue;
        }
        state["instance"] = it->first.substr(prefix.size());
        state["running"] = silent <= kLostAfterMs;
        out.push_back(std::move(state));
    }
    return out;
}

json Nodes::all() {
    const auto states = store_.list(kState);
    const auto restarts = store_.list(kRestart);
    auto out = json::array();
    for (const auto& [key, entry] : store_.list(kSettings)) {
        const auto node = key.substr(kSettings.size());
        const auto content = opened(node, entry.value);
        out.push_back({{"node", node},
                       {"component", content.at("component")},
                       {"version", content.at("version")},
                       {"changedBy", content.at("by")},
                       {"changedAt", content.at("at")},
                       {"restartAsked", restarts.contains(kRestart + node)},
                       {"instances", instances(states, node)}});
    }
    return out;
}

std::optional<json> Nodes::one(const std::string& node) {
    const auto document = read(node);
    if (!document) {
        return std::nullopt;
    }
    const auto& c = document->content;
    auto changed = json::array();
    for (const auto& change : c.at("changes")) {
        changed.push_back(change.at("path"));
    }
    return json{{"node", node},
                {"component", c.at("component")},
                {"version", c.at("version")},
                {"settings", with_changes(c.at("initial"), c.at("changes"))},
                {"changed", changed},
                {"instances", instances(store_.list(kState + node + "/"), node)}};
}

json Nodes::change(const std::string& node, const json& body) {
    const auto by = text(body, "by");
    if (!body.contains("settings") || !body.at("settings").is_object() ||
        !body.contains("version") || !body.at("version").is_number_integer()) {
        throw Refused(400, "settings and version: required");
    }
    const auto before = read(node);
    if (!before) {
        throw Refused(404, node + " has never started");
    }
    auto content = before->content;
    if (content.at("version") != body.at("version")) {
        throw Refused(409, "the settings were changed in the meantime");
    }
    // The console does not show how the node finds this service.
    auto settings = body.at("settings");
    for (const auto* key : {"node_config_base_url", "node_config_certs_dir"}) {
        if (content.at("initial").contains(key)) {
            settings[key] = content.at("initial").at(key);
        }
    }
    auto changes = changes_between(content.at("initial"), settings);
    for (const auto& change : changes) {
        const auto setting = change.at("path").at(0).get<std::string>();
        if (nf_config::is_local(setting)) {
            throw Refused(409, setting + ": stays as the node's own file has it");
        }
    }
    content["changes"] = std::move(changes);
    content["version"] = content.at("version").get<int>() + 1;
    content["by"] = by;
    content["at"] = clock_();
    const auto document = sealed(node, content);
    if (tables_ != nullptr && SettingsTables::has(content.at("component"))) {
        tables_->save(node,
                      content,
                      settings,
                      body.at("version").get<std::int64_t>(),
                      sha256_hex(document),
                      SettingsTables::Reason::Operator);
        // Stored. Should etcd not take it now, synchronize() brings it there.
        try {
            if (!store_.put_if(kSettings + node, document, before->revision)) {
                deliver(node);
            }
        } catch (const StoreUnavailable& e) {
            spdlog::warn("node-config: {} gets version {} later: {}",
                         node,
                         content.at("version").dump(),
                         e.what());
        }
    } else if (!store_.put_if(kSettings + node, document, before->revision)) {
        throw Refused(409, "the settings were changed in the meantime");
    }
    return {{"version", content.at("version")}};
}

void Nodes::deliver(const std::string& node) {
    const auto kept = tables_->changes(node);
    for (int attempt = 0; kept && attempt < 20; ++attempt) {
        auto now = read(node);
        if (!now || now->content.at("version") >= kept->at("version")) {
            return;
        }
        now->content.update(*kept);
        if (store_.put_if(kSettings + node, sealed(node, now->content), now->revision)) {
            return;
        }
    }
}

void Nodes::synchronize() {
    if (tables_ == nullptr) {
        return;
    }
    const auto kept = tables_->nodes();
    for (const auto& [key, entry] : store_.list(kSettings)) {
        const auto node = key.substr(kSettings.size());
        const auto it = kept.find(node);
        const auto digest = sha256_hex(entry.value);
        if (it != kept.end() && it->second.delivered == digest) {
            continue;
        }
        const auto content = opened(node, entry.value);
        if (!SettingsTables::has(content.at("component"))) {
            continue;
        }
        const auto version = content.at("version").get<std::int64_t>();
        if (it != kept.end() && it->second.version > version) {
            deliver(node); // the next round writes down that etcd has it
            continue;
        }
        try {
            tables_->save(node,
                          content,
                          with_changes(content.at("initial"), content.at("changes")),
                          version,
                          digest,
                          SettingsTables::Reason::Program);
        } catch (const Refused& e) {
            // It runs with them all the same; an operator's change of this node is refused until
            // then.
            if (e.status != 409 && std::exchange(without_place_[node], digest) != digest) {
                spdlog::error(
                    "node-config: the settings of {} are not in PostgreSQL: {}", node, e.what());
            }
        }
    }
}

json Nodes::history(const std::string& node) {
    const auto document = read(node);
    if (!document || tables_ == nullptr ||
        !SettingsTables::has(document->content.at("component"))) {
        throw Refused(404, "no history of " + node);
    }
    return tables_->history(node);
}

void Nodes::restart(const std::string& node, const json& body) {
    const auto by = text(body, "by");
    const auto all = instances(store_.list(kState + node + "/"), node);
    const auto running =
        std::ranges::count_if(all, [](const json& i) { return i.at("running").get<bool>(); });
    if (running == 0) {
        throw Refused(409, "no instance of " + node + " runs");
    }
    // ADR-1029: a program that refuses a setting while it runs does not start with it either.
    for (const auto& i : all) {
        const auto refused = i.value("refused", json::object());
        if (i.at("running").get<bool>() && !refused.empty()) {
            throw Refused(409,
                          node + " refuses " + refused.begin().key() +
                              " and would not start with it: correct it first");
        }
    }
    store_.put(kRestart + node, json{{"by", by}, {"at", clock_()}, {"running", running}}.dump());
}

} // namespace node_config
