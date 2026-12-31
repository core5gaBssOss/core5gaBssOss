// ADR-0999: running operations in a store, for the next start. No key is in it: what is needed to
// ask the ADM for a device's key again is.

#include <spdlog/spdlog.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include "aka_crypto/eap_aka_prime.hpp"
#include "aka_crypto/hex.hpp"
#include "operations.hpp"

namespace aiotf {

using nlohmann::json;
namespace n2 = ngap::aiot;

namespace {

std::string text(const aiot::Bytes& octets) {
    return aka_crypto::eap::base64_encode(octets);
}
aiot::Bytes octets(const json& saved) {
    const auto out = aka_crypto::eap::base64_decode(saved.get<std::string>());
    if (!out.has_value()) {
        throw std::runtime_error("not base64");
    }
    return *out;
}
aiot::Rand rand_of(const json& saved) {
    const auto out = aka_crypto::from_hex<std::tuple_size_v<aiot::Rand>>(saved.get<std::string>());
    if (!out.has_value()) {
        throw std::runtime_error("no random number");
    }
    return *out;
}

json areas_json(const std::vector<n2::Area>& areas) {
    json out = json::array();
    for (const auto& area : areas) {
        out.push_back(area_id(area));
    }
    return out;
}
std::vector<n2::Area> areas_of(const json& saved) {
    std::vector<n2::Area> out;
    for (const auto& id : saved) {
        const auto area = area_of(id);
        if (!area.has_value()) {
            throw std::runtime_error("no area");
        }
        out.push_back(*area);
    }
    return out;
}

json request_json(const Request& request) {
    json out{{"af", request.af},
             {"notify", request.notify},
             {"devices", json::array()},
             {"locations", request.locations},
             {"command", static_cast<int>(request.command)},
             {"offset", request.offset},
             {"length", request.length},
             {"data", text(request.data)}};
    if (request.areas.has_value()) {
        out["areas"] = areas_json(*request.areas);
    }
    for (const auto& device : request.devices) {
        out["devices"].push_back(text(device));
    }
    if (request.filter.has_value()) {
        out["filter"] = text(*request.filter);
    }
    if (request.about.has_value()) {
        out["about"] = *request.about;
    }
    if (request.interval.has_value()) {
        out["interval"] = request.interval->count();
    }
    if (request.allowed.has_value()) {
        out["allowed"] = json::array();
        for (const auto& allowed : *request.allowed) {
            json one{{"device", text(allowed.device)}, {"filter", json::array()}};
            for (const auto& part : allowed.filter) {
                one["filter"].push_back({{"type", part.type},
                                         {"offset", part.offset},
                                         {"octets", text(part.value.octets)},
                                         {"count", part.value.count}});
            }
            out["allowed"].push_back(std::move(one));
        }
    }
    return out;
}
Request request_of(const json& saved) {
    Request out;
    out.af = saved.at("af");
    out.notify = saved.at("notify");
    out.locations = saved.at("locations");
    const auto command = saved.at("command").get<int>();
    if (command < 0 || command > static_cast<int>(Command::Disable)) {
        throw std::runtime_error("no command");
    }
    out.command = static_cast<Command>(command);
    out.offset = saved.at("offset");
    out.length = saved.at("length");
    out.data = octets(saved.at("data"));
    if (saved.contains("areas")) {
        out.areas = areas_of(saved.at("areas"));
    }
    for (const auto& device : saved.at("devices")) {
        out.devices.push_back(octets(device));
    }
    if (saved.contains("filter")) {
        out.filter = octets(saved.at("filter"));
    }
    if (saved.contains("about")) {
        out.about = saved.at("about").get<std::uint16_t>();
    }
    if (saved.contains("interval")) {
        out.interval = std::chrono::seconds(saved.at("interval").get<std::int64_t>());
    }
    if (saved.contains("allowed")) {
        out.allowed.emplace();
        for (const auto& one : saved.at("allowed")) {
            Request::Allowed allowed{octets(one.at("device")), {}};
            for (const auto& part : one.at("filter")) {
                aiot::FilterElement element;
                element.type = part.at("type");
                element.offset = part.at("offset");
                element.value.octets = octets(part.at("octets"));
                element.value.count = part.at("count");
                allowed.filter.push_back(std::move(element));
            }
            out.allowed->push_back(std::move(allowed));
        }
    }
    return out;
}

} // namespace

json Operations::to_json(const Operation& op, const std::vector<Node>& nodes) {
    json out{{"id", op.id},
             {"request", request_json(op.request)},
             {"randN", aka_crypto::to_hex(op.rand_n)},
             {"sessions", json::array()},
             {"found", json::array()},
             {"results", op.results},
             {"toldAny", op.told_any},
             {"notAuthentic", op.not_authentic},
             {"ended", op.ended}};
    for (const auto& device : op.found) {
        out["found"].push_back(text(device));
    }
    for (const auto& [correlation, session] : op.sessions) {
        json one{{"correlation", correlation},
                 {"node", nodes.at(session.node).id},
                 {"readers", json::array()},
                 {"areas", areas_json(session.where.areas)},
                 {"deadline",
                  std::chrono::duration_cast<std::chrono::milliseconds>(
                      session.deadline.time_since_epoch())
                      .count()},
                 {"inventoried", session.inventoried},
                 {"finished", session.finished},
                 {"waiting", json::array()}};
        for (const auto& reader : session.where.readers) {
            one["readers"].push_back(reader.index);
        }
        if (session.device.has_value()) {
            one["device"] = text(*session.device);
        }
        for (const auto& [id, waiting] : session.waiting) {
            one["waiting"].push_back({{"id", id},
                                      {"device", text(waiting.device)},
                                      {"randD", aka_crypto::to_hex(waiting.rand_d)},
                                      {"reader", waiting.reader}});
        }
        out["sessions"].push_back(std::move(one));
    }
    return out;
}

Operations::Operation Operations::from_json(const json& saved, const std::vector<Node>& nodes) {
    Operation op;
    op.id = saved.at("id");
    op.request = request_of(saved.at("request"));
    op.rand_n = rand_of(saved.at("randN"));
    op.results = saved.at("results");
    op.told_any = saved.at("toldAny");
    op.not_authentic = saved.at("notAuthentic");
    op.ended = saved.at("ended");
    for (const auto& device : saved.at("found")) {
        op.found.insert(octets(device));
    }
    for (const auto& one : saved.at("sessions")) {
        const auto node = std::ranges::find(nodes, one.at("node"), &Node::id);
        if (node == nodes.end()) {
            spdlog::warn("aiotf: operation {}: gNB {} is not in the settings any more",
                         op.id,
                         one.at("node").dump());
            continue;
        }
        Session session;
        session.node = static_cast<std::size_t>(node - nodes.begin());
        session.where.node = session.node;
        session.where.areas = areas_of(one.at("areas"));
        for (const auto& index : one.at("readers")) {
            session.where.readers.push_back({node->gnb, index.get<std::uint16_t>()});
        }
        if (one.contains("device")) {
            session.device = octets(one.at("device"));
        }
        session.deadline =
            Clock::time_point(std::chrono::milliseconds(one.at("deadline").get<std::int64_t>()));
        session.inventoried = one.at("inventoried");
        session.finished = one.at("finished");
        for (const auto& waiting : one.at("waiting")) {
            session.waiting.emplace(waiting.at("id").get<std::uint32_t>(),
                                    Waiting{octets(waiting.at("device")),
                                            rand_of(waiting.at("randD")),
                                            std::nullopt,
                                            waiting.at("reader").get<std::uint16_t>()});
        }
        op.sessions.emplace(one.at("correlation").get<std::uint16_t>(), std::move(session));
    }
    return op;
}

void Operations::save(const Operation& op) {
    if (settings_.store == nullptr) {
        return;
    }
    if (op.sessions.empty()) {
        settings_.store->remove(op.id);
    } else {
        settings_.store->put(op.id, to_json(op, settings_.nodes).dump());
    }
}

void Operations::restore() {
    if (settings_.store == nullptr) {
        return;
    }
    std::size_t count = 0;
    for (const auto& [id, saved] : settings_.store->load()) {
        try {
            auto op = from_json(json::parse(saved), settings_.nodes);
            {
                const std::lock_guard lock(mutex_);
                running_ += op.ended ? 0 : 1;
                for (const auto& [correlation, session] : op.sessions) {
                    correlations_.insert(correlation);
                }
            }
            auto& shard = shard_of(id);
            ++count;
            // Without a gNB in the settings nothing more comes: its application is told now.
            post(shard, [this, &shard, op = std::make_shared<Operation>(std::move(op))] {
                auto& mine = shard.operations.emplace(op->id, std::move(*op)).first->second;
                if (mine.sessions.empty()) {
                    tell(mine);
                    save(mine);
                    shard.operations.erase(mine.id);
                }
            });
        } catch (const std::exception& e) {
            spdlog::error("aiotf: operation {} cannot go on: {}", id, e.what());
            settings_.store->remove(id);
        }
    }
    if (count > 0) {
        spdlog::info("aiotf: goes on with {} operations of the run before", count);
    }
}

} // namespace aiotf
