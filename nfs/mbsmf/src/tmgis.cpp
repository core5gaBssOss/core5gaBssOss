#include "tmgis.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <stdexcept>

namespace mbsmf {
namespace {

using nlohmann::json;

constexpr const char* kNext = "next"; // no TMGI: those have two '-'

bool is_digits(const std::string& text, std::size_t shortest, std::size_t longest) {
    return text.size() >= shortest && text.size() <= longest &&
           std::ranges::all_of(text, [](unsigned char c) { return std::isdigit(c) != 0; });
}

std::optional<std::uint32_t> service_id(const std::string& text) { // 6 hexadecimal digits
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    return text.size() == 6 && error == std::errc{} && end == text.data() + text.size()
               ? std::optional(value)
               : std::nullopt;
}

std::string text_of(std::uint32_t service_id) {
    std::string out(6, '0');
    for (auto it = out.rbegin(); it != out.rend(); ++it, service_id >>= 4U) {
        *it = "0123456789ABCDEF"[service_id & 0xFU];
    }
    return out;
}

Refusal unknown(const std::string& which) {
    return {.status = 404,
            .cause = "UNKNOWN_TMGI",
            .why = "the TMGI " + which + " is expired or was not given out"};
}

} // namespace

tl::expected<std::vector<TmgiRange>, std::string> parse_ranges(const json& setting) {
    std::vector<TmgiRange> out;
    if (!setting.is_array() || setting.empty()) {
        return tl::unexpected("at least one range is needed");
    }
    try {
        for (const auto& one : setting) {
            const auto first = service_id(one.at("first_service_id").get<std::string>());
            const auto last = service_id(one.at("last_service_id").get<std::string>());
            TmgiRange range{.mcc = one.at("mcc").get<std::string>(),
                            .mnc = one.at("mnc").get<std::string>(),
                            .first = first.value_or(1),
                            .last = last.value_or(0)};
            if (!is_digits(range.mcc, 3, 3) || !is_digits(range.mnc, 2, 3)) {
                return tl::unexpected("mcc has 3 digits, and mnc 2 or 3");
            }
            if (!first.has_value() || !last.has_value()) {
                return tl::unexpected("an MBS Service ID has 6 hexadecimal digits");
            }
            if (range.first > range.last) {
                return tl::unexpected("first_service_id is after last_service_id");
            }
            if (std::ranges::any_of(out, [&](const TmgiRange& other) {
                    return other.mcc == range.mcc && other.mnc == range.mnc &&
                           other.first <= range.last && range.first <= other.last;
                })) {
                return tl::unexpected("two ranges have an MBS Service ID in common");
            }
            out.push_back(std::move(range));
        }
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    return out;
}

json ranges_for_nrf(const std::vector<TmgiRange>& ranges, const std::string& nid) {
    auto out = json::object();
    for (const auto& range : ranges) {
        json one{{"mbsServiceIdStart", text_of(range.first)},
                 {"mbsServiceIdEnd", text_of(range.last)},
                 {"plmnId", {{"mcc", range.mcc}, {"mnc", range.mnc}}}};
        if (!nid.empty()) {
            one["nid"] = nid;
        }
        out[std::to_string(out.size() + 1)] = std::move(one);
    }
    return out;
}

Tmgis::Tmgis(nf_config::StateMap& kept, std::vector<TmgiRange> ranges, Limits limits)
    : kept_(kept), ranges_(std::move(ranges)), limits_(limits) {
    for (const auto& range : ranges_) {
        size_ += std::uint64_t{range.last} - range.first + 1;
    }
    if (size_ == 0) {
        throw std::invalid_argument("no range of TMGIs");
    }
    for (const auto& [key, value] : kept_.load()) {
        const auto one = json::parse(value);
        if (key == kNext) {
            next_ = one.get<std::uint64_t>() % size_;
            continue;
        }
        const Time until{std::chrono::seconds(one.at("until").get<std::int64_t>())};
        const auto consumer = one.at("consumer").get<std::string>();
        given_[key] = {.tmgi = one.at("tmgi"), .consumer = consumer, .until = until};
        ends_.emplace(until, key);
        ++per_consumer_[consumer];
    }
}

void Tmgis::set(const Limits& limits) {
    const std::lock_guard lock(mutex_);
    limits_ = limits;
}

std::string Tmgis::key_of(const json& tmgi) const {
    auto id = tmgi.at("mbsServiceId").get<std::string>();
    std::ranges::transform(
        id, id.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const auto& network = tmgi.at("plmnId");
    return network.at("mcc").get<std::string>() + "-" + network.at("mnc").get<std::string>() + "-" +
           id;
}

json Tmgis::at(std::uint64_t position) const {
    for (const auto& range : ranges_) {
        const auto count = std::uint64_t{range.last} - range.first + 1;
        if (position < count) {
            return {{"mbsServiceId", text_of(range.first + static_cast<std::uint32_t>(position))},
                    {"plmnId", {{"mcc", range.mcc}, {"mnc", range.mnc}}}};
        }
        position -= count;
    }
    throw std::out_of_range("no such TMGI");
}

// The state first: what it does not take is not given out.
void Tmgis::hold(const std::string& key, One one) {
    kept_.put(key,
              json{{"tmgi", one.tmgi},
                   {"consumer", one.consumer},
                   {"until", one.until.time_since_epoch().count()}}
                  .dump());
    if (const auto old = given_.find(key); old != given_.end()) {
        ends_.erase({old->second.until, key});
    } else {
        ++per_consumer_[one.consumer];
    }
    ends_.emplace(one.until, key);
    given_[key] = std::move(one);
}

void Tmgis::drop(const std::string& key) {
    const auto it = given_.find(key);
    if (it == given_.end()) {
        return;
    }
    kept_.remove(key);
    ends_.erase({it->second.until, key});
    if (const auto count = per_consumer_.find(it->second.consumer); --count->second == 0) {
        per_consumer_.erase(count);
    }
    given_.erase(it);
}

void Tmgis::drop_expired(Time now) {
    while (!ends_.empty() && ends_.begin()->first <= now) {
        drop(std::string(ends_.begin()->second));
    }
}

tl::expected<Tmgis::Given, Refusal>
Tmgis::allocate(const std::string& consumer, int number, Time now) {
    // TS 29.532 table 6.1.3.2.3.1-3.
    if (number < 1 || number > 255) {
        return tl::unexpected(Refusal{
            .status = 403, .cause = "MANDATORY_IE_INCORRECT", .why = "tmgiNumber is 1 to 255"});
    }
    const auto wanted = static_cast<std::size_t>(number);
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    const auto mine = per_consumer_.find(consumer);
    if ((mine == per_consumer_.end() ? 0 : mine->second) + wanted > limits_.most_per_consumer) {
        return tl::unexpected(Refusal{.status = 403,
                                      .cause = "MANDATORY_IE_INCORRECT",
                                      .why = "one consumer has at most " +
                                             std::to_string(limits_.most_per_consumer) + " TMGIs"});
    }
    std::vector<std::pair<std::string, json>> found;
    auto position = next_;
    if (given_.size() + wanted <= limits_.most) {
        for (std::uint64_t looked = 0; looked < size_ && found.size() < wanted; ++looked) {
            auto tmgi = at(position);
            position = (position + 1) % size_;
            if (auto key = key_of(tmgi); !given_.contains(key)) {
                found.emplace_back(std::move(key), std::move(tmgi));
            }
        }
    }
    if (found.size() < wanted) {
        return tl::unexpected(Refusal{.status = 500,
                                      .cause = "INSUFFICIENT_RESOURCES",
                                      .why = "there are not so many free TMGIs"});
    }
    Given out{.tmgis = json::array(), .until = now + limits_.lifetime};
    kept_.put(kNext, json(position).dump());
    next_ = position;
    for (auto& [key, tmgi] : found) {
        out.tmgis.push_back(tmgi);
        hold(key, {.tmgi = std::move(tmgi), .consumer = consumer, .until = out.until});
    }
    return out;
}

tl::expected<std::set<std::string>, Refusal> Tmgis::held(const json& tmgis) const {
    std::set<std::string> out;
    for (const auto& tmgi : tmgis) {
        auto key = key_of(tmgi);
        if (!given_.contains(key)) {
            return tl::unexpected(unknown(key));
        }
        out.insert(std::move(key));
    }
    return out;
}

tl::expected<Tmgis::Given, Refusal> Tmgis::refresh(const json& tmgis, Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    const auto keys = held(tmgis);
    if (!keys.has_value()) {
        return tl::unexpected(keys.error());
    }
    Given out{.tmgis = json::array(), .until = now + limits_.lifetime};
    for (const auto& key : *keys) {
        auto one = given_.at(key);
        one.until = out.until;
        out.tmgis.push_back(one.tmgi);
        hold(key, std::move(one));
    }
    return out;
}

std::optional<Refusal> Tmgis::deallocate(const json& tmgis, Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    const auto keys = held(tmgis);
    if (!keys.has_value()) {
        return keys.error();
    }
    for (const auto& key : *keys) {
        drop(key);
    }
    return std::nullopt;
}

void Tmgis::deallocate_all(const std::string& consumer, Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    std::vector<std::string> mine;
    for (const auto& [key, one] : given_) {
        if (one.consumer == consumer) {
            mine.push_back(key);
        }
    }
    std::ranges::for_each(mine, [this](const auto& key) { drop(key); });
}

std::optional<Time> Tmgis::until(const nlohmann::json& tmgi, Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    const auto it = given_.find(key_of(tmgi));
    return it == given_.end() ? std::nullopt : std::optional(it->second.until);
}

void Tmgis::keep(const nlohmann::json& tmgi, Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    const auto it = given_.find(key_of(tmgi));
    if (it != given_.end() && it->second.until - now < limits_.lifetime / 2) {
        auto one = it->second;
        one.until = now + limits_.lifetime;
        hold(it->first, std::move(one));
    }
}

std::size_t Tmgis::in_use(Time now) {
    const std::lock_guard lock(mutex_);
    drop_expired(now);
    return given_.size();
}

} // namespace mbsmf
