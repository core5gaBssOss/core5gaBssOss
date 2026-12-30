#include "facts.hpp"

#include <algorithm>
#include <cctype>
#include <regex>
#include <unordered_map>

namespace chf {

using nlohmann::json;

namespace {

constexpr std::int64_t kKeepMs = 8LL * 24 * 3600 * 1000;

FactHistory parse(const std::string& stored) {
    FactHistory out;
    const auto entries = json::parse(stored, nullptr, false);
    if (!entries.is_array()) {
        return out;
    }
    for (const auto& entry : entries) {
        if (entry.is_array() && entry.size() == 2 && entry[0].is_number_integer()) {
            out.emplace_back(entry[0].get<std::int64_t>(), entry[1]);
        }
    }
    return out;
}

} // namespace

std::int64_t unix_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool Facts::is_subject(const std::string& name) {
    static const std::regex kName("^[A-Za-z0-9._@-]{1,128}$");
    return std::regex_match(name, kName);
}

bool Facts::is_fact(const std::string& name) {
    static const std::regex kName("^[A-Za-z0-9._-]{1,64}$");
    return std::regex_match(name, kName);
}

void Facts::set(const std::string& subject,
                const std::string& fact,
                const json& value,
                std::optional<std::int64_t> until,
                std::optional<std::int64_t> since) {
    // The entries stay text here: Lua would turn an empty list or a large number into another one.
    static const std::string kSwap = R"(
local before = redis.call('HGET', KEYS[1], ARGV[1]) or ''
if before ~= ARGV[2] then return 0 end
redis.call('HSET', KEYS[1], ARGV[1], ARGV[3])
redis.call('EXPIRE', KEYS[1], ARGV[4])
return 1)";
    const auto key = "chf:facts:" + redis_.tag(subject);
    for (int attempt = 0; attempt < 100; ++attempt) {
        const auto stored = redis_.with([&](auto& r) { return r.hget(key, fact); });
        auto history = stored ? parse(*stored) : FactHistory{};
        const auto now = unix_ms();
        std::erase_if(history, [now](const auto& entry) { return entry.first > now; });
        auto from = std::min(since.value_or(now), now);
        if (!history.empty()) {
            from = std::max(from, history.back().first);
        }
        if (value_at(history, now) != value) {
            history.emplace_back(from, value);
        }
        // Of what is older than eight days only the last value is needed.
        while (history.size() > 1 && (history[1].first <= now - kKeepMs || history.size() > 5000)) {
            history.erase(history.begin());
        }
        if (until.has_value()) {
            history.emplace_back(*until, json());
        }
        json entries = json::array();
        for (const auto& [since, what] : history) {
            entries.push_back(json::array({since, what}));
        }
        const std::vector<std::string> keys{key};
        const std::vector<std::string> args{
            fact, stored ? *stored : "", entries.dump(), std::to_string(30 * 24 * 3600)};
        if (redis_.with([&](auto& r) {
                return r.template eval<long long>(
                    kSwap, keys.begin(), keys.end(), args.begin(), args.end());
            }) == 1) {
            return;
        }
    }
    throw std::runtime_error("fact " + fact + " of " + subject + " is changed by too many at once");
}

FactHistory Facts::history(const std::string& subject, const std::string& fact) const {
    const auto key = "chf:facts:" + redis_.tag(subject);
    const auto stored = redis_.with([&](auto& r) { return r.hget(key, fact); });
    return stored ? parse(*stored) : FactHistory{};
}

FactHistory Facts::history(const std::vector<std::string>& subjects,
                           const std::string& fact) const {
    for (const auto& subject : subjects) {
        if (auto found = history(subject, fact); !found.empty()) {
            return found;
        }
    }
    return {};
}

json Facts::now(const std::vector<std::string>& subjects) const {
    json out = json::object();
    const auto ms = unix_ms();
    for (const auto& subject : subjects) {
        const auto key = "chf:facts:" + redis_.tag(subject);
        std::unordered_map<std::string, std::string> fields;
        redis_.with([&](auto& r) {
            r.hgetall(key, std::inserter(fields, fields.end()));
            return 0;
        });
        for (const auto& [fact, stored] : fields) {
            if (!out.contains(fact)) {
                out[fact] = value_at(parse(stored), ms);
            }
        }
    }
    return out;
}

std::vector<std::string> fact_subjects(const std::string& supi, const json& attributes) {
    std::vector<std::string> out;
    const auto add = [&out](const std::string& name) {
        if (Facts::is_subject(name) && std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(name);
        }
    };
    add(supi);
    for (const auto* id : {"servedGPSI", // the same subscriber, by the name that servers know
                           "NEF.externalIndividualIdentifier",
                           "NEF.externalGroupIdentifier"}) {
        if (const auto it = attributes.find(id); it != attributes.end() && it->is_string()) {
            add(it->get<std::string>());
        }
    }
    if (const auto slice = attributes.find("sNSSAI");
        slice != attributes.end() && slice->is_object() && slice->contains("sst")) {
        const auto sst = "slice-" + slice->at("sst").dump();
        if (slice->contains("sd") && slice->at("sd").is_string()) {
            auto sd = slice->at("sd").get<std::string>(); // hex digits, in either case
            std::ranges::transform(sd, sd.begin(), [](unsigned char c) { return std::tolower(c); });
            add(sst + "-" + sd);
        }
        add(sst);
    }
    add("network");
    return out;
}

} // namespace chf
