#include "event_bus_view.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <librdkafka/rdkafka.h>
#include <map>
#include <memory>
#include <set>

#include "database_load.hpp"
#include "database_view.hpp"

namespace oam_gui_bff {

using nlohmann::json;

namespace {

constexpr int kTimeoutMs = 5000;

template <auto Free> struct Freed {
    template <typename T> void operator()(T* p) const { Free(p); }
};
template <typename T, auto Free> using Owned = std::unique_ptr<T, Freed<Free>>;

using Client = Owned<rd_kafka_t, rd_kafka_destroy>;
using Queue = Owned<rd_kafka_queue_t, rd_kafka_queue_destroy>;
using Options = Owned<rd_kafka_AdminOptions_t, rd_kafka_AdminOptions_destroy>;
using Event = Owned<rd_kafka_event_t, rd_kafka_event_destroy>;
using Partitions = Owned<rd_kafka_topic_partition_list_t, rd_kafka_topic_partition_list_destroy>;

class Bus {
public:
    explicit Bus(const std::string& brokers) {
        std::array<char, 512> why{};
        auto* conf = rd_kafka_conf_new();
        for (const auto& [key, value] :
             std::map<std::string, std::string>{{"bootstrap.servers", brokers},
                                                {"client.id", "oam-gui-bff"},
                                                {"socket.timeout.ms", "5000"},
                                                {"log_level", "0"}}) {
            if (rd_kafka_conf_set(conf, key.c_str(), value.c_str(), why.data(), why.size()) !=
                RD_KAFKA_CONF_OK) {
                rd_kafka_conf_destroy(conf);
                throw DatabaseUnavailable(std::string("The event bus: ") + why.data());
            }
        }
        client_.reset(rd_kafka_new(RD_KAFKA_PRODUCER, conf, why.data(), why.size()));
        if (!client_) {
            rd_kafka_conf_destroy(conf);
            throw DatabaseUnavailable(std::string("The event bus: ") + why.data());
        }
        queue_.reset(rd_kafka_queue_new(client_.get()));
    }

    rd_kafka_t* get() const { return client_.get(); }

    // Sends one question and waits for its answer; nullptr with `why` set when there is none.
    Event ask(rd_kafka_admin_op_t op,
              const std::function<void(const rd_kafka_AdminOptions_t*, rd_kafka_queue_t*)>& send,
              std::string& why) const {
        std::array<char, 256> text{};
        const Options options(rd_kafka_AdminOptions_new(client_.get(), op));
        rd_kafka_AdminOptions_set_request_timeout(
            options.get(), kTimeoutMs, text.data(), text.size());
        send(options.get(), queue_.get());
        Event event(rd_kafka_queue_poll(queue_.get(), kTimeoutMs + 500));
        if (!event) {
            why = "no answer";
        } else if (rd_kafka_event_error(event.get()) != RD_KAFKA_RESP_ERR_NO_ERROR) {
            why = rd_kafka_event_error_string(event.get());
            event.reset();
        }
        return event;
    }

private:
    Client client_;
    Queue queue_;
};

using Offsets = std::map<std::pair<std::string, int>, std::int64_t>;

Offsets ends_of(const Bus& bus, const json& topics, bool first, std::string& why) {
    const Partitions wanted(rd_kafka_topic_partition_list_new(16));
    for (const auto& t : topics)
        for (int p = 0; p < t.at("partitions").get<int>(); ++p)
            rd_kafka_topic_partition_list_add(
                wanted.get(), t.at("name").get_ref<const std::string&>().c_str(), p)
                ->offset = first ? RD_KAFKA_OFFSET_SPEC_EARLIEST : RD_KAFKA_OFFSET_SPEC_LATEST;
    Offsets out;
    if (wanted->cnt == 0)
        return out;
    const auto event = bus.ask(
        RD_KAFKA_ADMIN_OP_LISTOFFSETS,
        [&](const auto* options, auto* queue) {
            rd_kafka_ListOffsets(bus.get(), wanted.get(), options, queue);
        },
        why);
    if (!event)
        return out;
    std::size_t count = 0;
    const auto* const infos =
        rd_kafka_ListOffsets_result_infos(rd_kafka_event_ListOffsets_result(event.get()), &count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto* const p = rd_kafka_ListOffsetsResultInfo_topic_partition(infos[i]);
        if (p->err == RD_KAFKA_RESP_ERR_NO_ERROR)
            out[{p->topic, p->partition}] = p->offset;
    }
    return out;
}

// What the settings of each topic are, those that a person asks for.
void add_settings(const Bus& bus, json& topics) {
    static const std::set<std::string> kShown{"min.insync.replicas",
                                              "retention.ms",
                                              "retention.bytes",
                                              "cleanup.policy",
                                              "segment.bytes",
                                              "max.message.bytes",
                                              "compression.type"};
    std::vector<rd_kafka_ConfigResource_t*> wanted;
    for (const auto& t : topics)
        wanted.push_back(rd_kafka_ConfigResource_new(
            RD_KAFKA_RESOURCE_TOPIC, t.at("name").get_ref<const std::string&>().c_str()));
    if (wanted.empty())
        return;
    std::string why;
    const auto event = bus.ask(
        RD_KAFKA_ADMIN_OP_DESCRIBECONFIGS,
        [&](const auto* options, auto* queue) {
            rd_kafka_DescribeConfigs(bus.get(), wanted.data(), wanted.size(), options, queue);
        },
        why);
    rd_kafka_ConfigResource_destroy_array(wanted.data(), wanted.size());
    if (!event)
        return;
    std::size_t count = 0;
    const auto* const found = rd_kafka_DescribeConfigs_result_resources(
        rd_kafka_event_DescribeConfigs_result(event.get()), &count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::string name = rd_kafka_ConfigResource_name(found[i]);
        const auto topic =
            std::ranges::find_if(topics, [&](const json& t) { return t.at("name") == name; });
        if (topic == topics.end())
            continue;
        std::size_t entries = 0;
        const auto* const all = rd_kafka_ConfigResource_configs(found[i], &entries);
        for (std::size_t e = 0; e < entries; ++e) {
            const std::string key = rd_kafka_ConfigEntry_name(all[e]);
            const auto* const value = rd_kafka_ConfigEntry_value(all[e]);
            if (kShown.contains(key) && value != nullptr)
                (*topic)["settings"][key] = value;
        }
    }
}

// How many of its members read, and how far it is behind, in each topic and in all.
void add_offsets(const Bus& bus, json& group, const Offsets& last) {
    const auto name = group.at("name").get<std::string>();
    auto* wanted = rd_kafka_ListConsumerGroupOffsets_new(name.c_str(), nullptr);
    std::string why;
    const auto event = bus.ask(
        RD_KAFKA_ADMIN_OP_LISTCONSUMERGROUPOFFSETS,
        [&](const auto* options, auto* queue) {
            rd_kafka_ListConsumerGroupOffsets(bus.get(), &wanted, 1, options, queue);
        },
        why);
    rd_kafka_ListConsumerGroupOffsets_destroy(wanted);
    if (!event)
        return;
    std::size_t count = 0;
    const auto* const found = rd_kafka_ListConsumerGroupOffsets_result_groups(
        rd_kafka_event_ListConsumerGroupOffsets_result(event.get()), &count);
    std::map<std::string, std::int64_t> behind;
    std::int64_t all = 0;
    std::int64_t read = 0;
    int parts = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* const list = rd_kafka_group_result_partitions(found[i]);
        for (int p = 0; list != nullptr && p < list->cnt; ++p) {
            const auto& at = list->elems[p];
            const auto end = last.find({at.topic, at.partition});
            if (at.offset < 0 || end == last.end())
                continue;
            const auto lag = std::max<std::int64_t>(0, end->second - at.offset);
            behind[at.topic] += lag;
            all += lag;
            read += at.offset;
            ++parts;
        }
    }
    group["topics"] = json::array();
    for (const auto& [topic, lag] : behind)
        group["topics"].push_back({{"name", topic}, {"behind", lag}});
    group["behind"] = all;
    group["read"] = read;
    group["partitions"] = parts;
}

json groups_of(const Bus& bus, const Offsets& last) {
    json out = json::array();
    std::string why;
    const auto listed = bus.ask(
        RD_KAFKA_ADMIN_OP_LISTCONSUMERGROUPS,
        [&](const auto* options, auto* queue) {
            rd_kafka_ListConsumerGroups(bus.get(), options, queue);
        },
        why);
    if (!listed)
        return out;
    std::size_t count = 0;
    const auto* const names = rd_kafka_ListConsumerGroups_result_valid(
        rd_kafka_event_ListConsumerGroups_result(listed.get()), &count);
    std::vector<const char*> wanted;
    for (std::size_t i = 0; i < count && i < 100; ++i)
        wanted.push_back(rd_kafka_ConsumerGroupListing_group_id(names[i]));
    if (wanted.empty())
        return out;
    const auto described = bus.ask(
        RD_KAFKA_ADMIN_OP_DESCRIBECONSUMERGROUPS,
        [&](const auto* options, auto* queue) {
            rd_kafka_DescribeConsumerGroups(
                bus.get(), wanted.data(), wanted.size(), options, queue);
        },
        why);
    if (!described)
        return out;
    const auto* const groups = rd_kafka_DescribeConsumerGroups_result_groups(
        rd_kafka_event_DescribeConsumerGroups_result(described.get()), &count);
    for (std::size_t i = 0; i < count; ++i) {
        json hosts = json::array();
        const auto members = rd_kafka_ConsumerGroupDescription_member_count(groups[i]);
        for (std::size_t m = 0; m < members; ++m) {
            const auto* const member = rd_kafka_ConsumerGroupDescription_member(groups[i], m);
            hosts.push_back({{"program", rd_kafka_MemberDescription_client_id(member)},
                             {"from", rd_kafka_MemberDescription_host(member)}});
        }
        json group{{"name", rd_kafka_ConsumerGroupDescription_group_id(groups[i])},
                   {"state",
                    rd_kafka_consumer_group_state_name(
                        rd_kafka_ConsumerGroupDescription_state(groups[i]))},
                   {"readers", members},
                   {"members", std::move(hosts)}};
        add_offsets(bus, group, last);
        out.push_back(std::move(group));
    }
    return out;
}

} // namespace

std::vector<nf_config::Database> event_buses_of(const json& settings) {
    std::vector<nf_config::Database> out;
    constexpr std::string_view kEnd = "event_bus_brokers";
    for (const auto& [key, value] : settings.items()) {
        if (!key.ends_with(kEnd) || !value.is_string() || value.get<std::string>().empty())
            continue;
        const auto prefix = key.substr(0, key.size() - std::string_view("brokers").size());
        nf_config::Database bus;
        bus.setting = key;
        bus.kind = "Kafka";
        bus.host = value.get<std::string>();
        bus.name = settings.value(prefix + "topic", "");
        out.push_back(std::move(bus));
    }
    return out;
}

json event_bus_overview(const nf_config::Database& bus_of) {
    const auto start = std::chrono::steady_clock::now();
    const Bus bus(bus_of.host);
    const rd_kafka_metadata_t* raw = nullptr;
    if (const auto rc = rd_kafka_metadata(bus.get(), 1, nullptr, &raw, kTimeoutMs);
        rc != RD_KAFKA_RESP_ERR_NO_ERROR)
        throw DatabaseUnavailable("The event bus does not answer: " +
                                  std::string(rd_kafka_err2str(rc)));
    const Owned<const rd_kafka_metadata_t, rd_kafka_metadata_destroy> all(raw);
    const auto took =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    std::map<int, int> leads;
    json topics = json::array();
    for (int i = 0; i < all->topic_cnt; ++i) {
        const auto& t = all->topics[i];
        if (std::string_view(t.topic).starts_with("__"))
            continue; // what Kafka keeps for itself
        std::map<int, int> leaders;
        int without = 0;
        int missing = 0;
        int copies = 0;
        for (int p = 0; p < t.partition_cnt; ++p) {
            const auto& part = t.partitions[p];
            copies = std::max(copies, part.replica_cnt);
            missing += part.isr_cnt < part.replica_cnt ? 1 : 0;
            if (part.leader < 0) {
                ++without;
            } else {
                ++leaders[part.leader];
                ++leads[part.leader];
            }
        }
        int most = 0;
        for (const auto& [_, n] : leaders)
            most = std::max(most, n);
        topics.push_back(
            {{"name", t.topic},
             {"own", t.topic == bus_of.name},
             {"partitions", t.partition_cnt},
             {"copies", copies},
             {"withoutLeader", without},
             {"copiesMissing", missing},
             {"leadsMostPercent", t.partition_cnt > 0 ? 100.0 * most / t.partition_cnt : 0.0},
             {"settings", json::object()}});
    }
    std::string why;
    const auto first = ends_of(bus, topics, true, why);
    const auto last = ends_of(bus, topics, false, why);
    std::int64_t written_all = 0;
    for (auto& t : topics) {
        std::int64_t written = 0;
        std::int64_t held = 0;
        for (int p = 0; p < t.at("partitions").get<int>(); ++p) {
            const std::pair key{t.at("name").get<std::string>(), p};
            if (!last.contains(key))
                continue;
            written += last.at(key);
            held += last.at(key) - (first.contains(key) ? first.at(key) : 0);
        }
        t["written"] = written;
        t["held"] = held; // at most: with compaction some are gone
        written_all += written;
    }
    add_settings(bus, topics);
    auto groups = groups_of(bus, last);
    std::int64_t behind = 0;
    std::int64_t read = 0;
    for (const auto& g : groups) {
        behind += g.value("behind", std::int64_t{0});
        read += g.value("read", std::int64_t{0});
    }
    json brokers = json::array();
    const auto controls = rd_kafka_controllerid(bus.get(), kTimeoutMs);
    for (int i = 0; i < all->broker_cnt; ++i)
        brokers.push_back(
            {{"id", all->brokers[i].id},
             {"name",
              std::string(all->brokers[i].host) + ":" + std::to_string(all->brokers[i].port)},
             {"controls", all->brokers[i].id == controls},
             {"leads", leads[all->brokers[i].id]}});
    json out{{"kind", "Kafka"},
             {"at",
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::system_clock::now().time_since_epoch())
                  .count()},
             {"counters", {{"written", written_all}, {"read", read}}},
             {"now", {{"behind", behind}, {"answerMs", took}}},
             {"brokers", std::move(brokers)},
             {"topics", std::move(topics)},
             {"groups", std::move(groups)}};
    out["improvements"] = improvements(out);
    return out;
}

} // namespace oam_gui_bff
