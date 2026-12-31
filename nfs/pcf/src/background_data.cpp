#include "background_data.hpp"

#include "sbi_core/datetime.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <limits>

namespace pcf {

using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr auto kKeepAfterItsEnd = 24h;

std::optional<std::chrono::minutes> clock_time(const std::string& text) {
    int hours = 0, minutes = 0, read = 0;
    if (text.size() != 5 || std::sscanf(text.c_str(), "%2d:%2d%n", &hours, &minutes, &read) != 2 ||
        read != 5 || hours < 0 || hours > 23 || minutes < 0 || minutes > 59) {
        return std::nullopt;
    }
    return std::chrono::hours(hours) + std::chrono::minutes(minutes);
}

struct Span {
    SystemTime start, stop;
};
std::optional<Span> span_of(const json& time_window) {
    const auto start = sbi_core::parse_rfc3339(time_window.value("startTime", std::string{}));
    const auto stop = sbi_core::parse_rfc3339(time_window.value("stopTime", std::string{}));
    return start && stop && *start < *stop ? std::optional(Span{*start, *stop}) : std::nullopt;
}

// Nothing: more than can be counted.
std::optional<std::uint64_t> volume_of(const json& data) {
    const auto each = data.value("volPerUe", json::object());
    const auto part = [&](const char* name) {
        const auto it = each.find(name);
        return it != each.end() && it->is_number_integer() && *it >= 0 ? it->get<std::uint64_t>()
                                                                       : std::uint64_t{0};
    };
    const auto number = data.value("numOfUes", std::int64_t{0});
    const auto ues = static_cast<std::uint64_t>(std::max<std::int64_t>(number, 0));
    std::uint64_t both = 0, all = 0;
    if (__builtin_add_overflow(part("downlinkVolume"), part("uplinkVolume"), &both) ||
        __builtin_mul_overflow(std::max(part("totalVolume"), both), ues, &all)) {
        return std::nullopt;
    }
    return all;
}

std::string slice_name(const json& snssai) {
    auto name = "slice-" + snssai.at("sst").dump();
    if (snssai.contains("sd") && snssai.at("sd").is_string()) {
        auto sd = snssai.at("sd").get<std::string>();
        std::ranges::transform(
            sd, sd.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        name += "-" + sd;
    }
    return name;
}

} // namespace

tl::expected<BackgroundDataSettings, std::string> parse_background_data(const json& setting) {
    BackgroundDataSettings out;
    try {
        out.utc_offset = std::chrono::minutes(setting.at("utc_offset_minutes").get<int>());
        out.most_offers = setting.at("most_offers").get<std::size_t>();
        out.look_every = std::chrono::seconds(setting.at("look_every_seconds").get<int>());
        for (const auto& one : setting.at("windows")) {
            const auto from = clock_time(one.at("from").get<std::string>());
            const auto to = clock_time(one.at("to").get<std::string>());
            if (!from || !to || *from == *to) {
                return tl::unexpected("a window needs two different times as \"01:30\"");
            }
            out.windows.push_back(
                {.from = *from,
                 .to = *to < *from ? *to + 24h : *to,
                 .rating_group = one.at("rating_group").get<std::int64_t>(),
                 .max_volume_bytes = one.at("max_volume_bytes").get<std::uint64_t>(),
                 .max_bit_rate_dl = one.value("max_bit_rate_dl", std::string{}),
                 .max_bit_rate_ul = one.value("max_bit_rate_ul", std::string{})});
        }
    } catch (const json::exception& e) {
        return tl::unexpected(e.what());
    }
    if (out.look_every < 1s) {
        return tl::unexpected("look_every_seconds starts at 1");
    }
    if (out.most_offers < 1 || std::chrono::abs(out.utc_offset) > 14h) {
        return tl::unexpected("most_offers starts at 1, utc_offset_minutes ends at 840");
    }
    return out;
}

tl::expected<std::vector<sbi_gen::TransferPolicy_Npcf_BDTPolicyControl>, std::string>
transfer_policies(const BackgroundDataSettings& settings,
                  const sbi_gen::BdtReqData& request,
                  const std::vector<json>& booked,
                  SystemTime now) {
    constexpr auto kLongestLook = std::chrono::days(31);
    const json asked = request;
    const auto wanted = span_of(asked.at("desTimeInt"));
    if (!wanted) {
        return tl::unexpected("desTimeInt has no start before its end");
    }
    const auto volume = volume_of(asked);
    if (request.numOfUes < 1 || !volume) {
        return tl::unexpected("numOfUes and volPerUe are no volume");
    }
    const auto from = std::max(wanted->start, now);
    const auto until = std::min(wanted->stop, from + kLongestLook);

    struct Offer {
        Span span;
        const BackgroundDataSettings::Window* window;
    };
    std::vector<Offer> found;
    const auto first = std::chrono::floor<std::chrono::days>(from + settings.utc_offset) - 24h;
    for (auto day = first; day - settings.utc_offset < until; day += 24h) {
        for (const auto& window : settings.windows) {
            const Span whole{day + window.from - settings.utc_offset,
                             day + window.to - settings.utc_offset};
            // Whole seconds, as they are written.
            const Span part{std::chrono::ceil<std::chrono::seconds>(std::max(whole.start, from)),
                            std::min(whole.stop, until)};
            if (part.stop - part.start < 1min) {
                continue;
            }
            std::uint64_t taken = *volume;
            for (const auto& other : booked) {
                const auto policy = other.value("transPolicy", json::object());
                const auto span = span_of(policy.value("recTimeInt", json::object()));
                if (!span || policy.value("ratingGroup", std::int64_t{-1}) != window.rating_group ||
                    span->start >= whole.stop || span->stop <= whole.start) {
                    continue;
                }
                const auto more = volume_of(other);
                if (!more || __builtin_add_overflow(taken, *more, &taken)) {
                    taken = std::numeric_limits<std::uint64_t>::max();
                    break;
                }
            }
            if (taken <= window.max_volume_bytes) {
                found.push_back({part, &window});
            }
        }
    }
    std::ranges::stable_sort(found, {}, [](const Offer& one) { return one.span.start; });
    std::vector<sbi_gen::TransferPolicy_Npcf_BDTPolicyControl> out;
    for (const auto& one : found) {
        if (out.size() == settings.most_offers) {
            break;
        }
        json policy{{"transPolicyId", out.size() + 1}, // 0 means none of them
                    {"ratingGroup", one.window->rating_group},
                    {"recTimeInt",
                     {{"startTime", sbi_core::format_rfc3339(one.span.start)},
                      {"stopTime", sbi_core::format_rfc3339(one.span.stop)}}}};
        if (!one.window->max_bit_rate_dl.empty()) {
            policy["maxBitRateDl"] = one.window->max_bit_rate_dl;
        }
        if (!one.window->max_bit_rate_ul.empty()) {
            policy["maxBitRateUl"] = one.window->max_bit_rate_ul;
        }
        out.push_back(policy.get<sbi_gen::TransferPolicy_Npcf_BDTPolicyControl>());
    }
    return out;
}

BackgroundData::BackgroundData(BackgroundDataSettings settings, Udr udr, Open open)
    : settings_(std::move(settings)), udr_(std::move(udr)), open_(std::move(open)) {
    if (offers()) {
        thread_ = std::thread([this] { run(); });
    }
}

BackgroundData::~BackgroundData() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

tl::expected<void, BackgroundData::Failure> BackgroundData::decide(sbi_gen::BdtPolicy& policy,
                                                                   const std::string& reference) {
    const std::lock_guard booking(booking_);
    const auto booked = udr_.all();
    if (!booked) {
        return tl::unexpected(Failure{Wrong::NoUdr, "the UDR does not say what is booked"});
    }
    auto offered =
        transfer_policies(settings_, *policy.bdtReqData, *booked, std::chrono::system_clock::now());
    if (!offered) {
        return tl::unexpected(Failure{Wrong::Request, offered.error()});
    }
    if (offered->empty()) {
        return tl::unexpected(Failure{Wrong::NoRoom, "no time window with room for this volume"});
    }
    sbi_gen::BdtPolicyData_Npcf_BDTPolicyControl data;
    data.bdtRefId = reference;
    data.transfPolicies = std::move(*offered);
    const bool one = data.transfPolicies.size() == 1;
    if (one) {
        data.selTransPolicyId = data.transfPolicies.front().transPolicyId;
    }
    policy.bdtPolData = std::move(data);
    return one ? book(policy) : tl::expected<void, Failure>{};
}

tl::expected<void, BackgroundData::Failure> BackgroundData::select(sbi_gen::BdtPolicy& policy,
                                                                   std::int64_t choice) {
    if (!policy.bdtPolData) {
        return tl::unexpected(Failure{Wrong::NotOffered, "no transfer policy was offered"});
    }
    auto& data = *policy.bdtPolData;
    const std::lock_guard booking(booking_);
    if (choice == 0) {
        if (data.selTransPolicyId.value_or(0) != 0 && !udr_.remove(data.bdtRefId)) {
            return tl::unexpected(Failure{Wrong::NoUdr, "the UDR does not remove the booking"});
        }
        data.selTransPolicyId = 0;
        const std::lock_guard lock(mutex_);
        look_ = true;
        cv_.notify_all();
        return {};
    }
    const auto one = std::ranges::find_if(
        data.transfPolicies, [&](const auto& offer) { return offer.transPolicyId == choice; });
    if (one == data.transfPolicies.end()) {
        return tl::unexpected(Failure{Wrong::NotOffered, "this transfer policy was not offered"});
    }
    // Others may have booked since the offer.
    auto booked = udr_.all();
    if (!booked) {
        return tl::unexpected(Failure{Wrong::NoUdr, "the UDR does not say what is booked"});
    }
    std::erase_if(*booked, [&](const json& other) {
        return other.value("bdtRefId", std::string{}) == data.bdtRefId;
    });
    const auto now = std::chrono::system_clock::now();
    const auto wanted = span_of(json(one->recTimeInt));
    auto request = *policy.bdtReqData;
    request.desTimeInt = one->recTimeInt;
    const auto still = transfer_policies(settings_, request, *booked, now);
    if (!wanted || !still || std::ranges::none_of(*still, [&](const auto& offer) {
            return offer.ratingGroup == one->ratingGroup;
        })) {
        return tl::unexpected(Failure{Wrong::NoRoom, "this time window is full or over by now"});
    }
    data.selTransPolicyId = choice;
    return book(policy);
}

tl::expected<void, BackgroundData::Failure> BackgroundData::book(const sbi_gen::BdtPolicy& policy) {
    const auto& data = *policy.bdtPolData;
    const json request = *policy.bdtReqData;
    json kept{{"bdtRefId", data.bdtRefId}, {"aspId", request.at("aspId")}};
    for (const auto& offer : data.transfPolicies) {
        if (offer.transPolicyId == data.selTransPolicyId) {
            kept["transPolicy"] = offer;
        }
    }
    for (const auto* name :
         {"nwAreaInfo", "numOfUes", "volPerUe", "dnn", "snssai", "trafficDes", "energyInd"}) {
        if (request.contains(name)) {
            kept[name] = request.at(name);
        }
    }
    if (request.contains("warnNotifReq")) {
        kept["warnNotifEnabled"] = request.at("warnNotifReq");
    }
    if (request.contains("notifUri")) {
        kept["notifUri"] = request.at("notifUri");
    }
    if (!udr_.put(data.bdtRefId, kept)) {
        return tl::unexpected(Failure{Wrong::NoUdr, "the UDR does not keep the booking"});
    }
    const std::lock_guard lock(mutex_);
    look_ = true;
    cv_.notify_all();
    return {};
}

void BackgroundData::run() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        look_ = false;
        lock.unlock();
        const auto now = std::chrono::system_clock::now();
        auto next = now + settings_.look_every;
        const auto booked = udr_.all();
        const auto applied =
            open_ ? udr_.applied() : std::optional(std::vector<json>{}); // nobody asks
        if (booked && applied) {
            std::map<std::string, SystemTime> open;
            for (const auto& one : *booked) {
                const auto policy = one.value("transPolicy", json::object());
                const auto span = span_of(policy.value("recTimeInt", json::object()));
                if (!span) {
                    continue;
                }
                if (span->stop + kKeepAfterItsEnd < now) {
                    if (const auto id = one.value("bdtRefId", std::string{}); !id.empty()) {
                        udr_.remove(id);
                    }
                    continue;
                }
                if (span->stop <= now) {
                    continue;
                }
                if (span->start > now) {
                    next = std::min(next, span->start);
                    continue;
                }
                const auto opens = [&](const std::string& whose) {
                    auto& until = open[whose];
                    until = std::max(until, span->stop);
                };
                if (const auto snssai = one.value("snssai", json::object());
                    snssai.contains("sst")) {
                    opens(slice_name(snssai));
                }
                for (const auto& who : *applied) {
                    if (who.value("bdtRefId", json()) != one.value("bdtRefId", json("none"))) {
                        continue;
                    }
                    for (const auto* name : {"supi", "interGroupId"}) {
                        if (who.contains(name) && who.at(name).is_string()) {
                            opens(who.at(name).get<std::string>());
                        }
                    }
                }
            }
            if (open_) {
                for (const auto& [whose, until] : told_) {
                    if (!open.contains(whose) && until > now) {
                        open_(whose, std::nullopt); // given back before its end
                    }
                }
                for (const auto& [whose, until] : open) {
                    if (const auto before = told_.find(whose);
                        before == told_.end() || before->second != until) {
                        open_(whose, until);
                    }
                }
                told_ = std::move(open);
            }
        } else {
            spdlog::warn("pcf: the UDR does not say which background data windows are booked");
        }
        lock.lock();
        cv_.wait_until(lock, next, [this] { return stopping_ || look_; });
    }
}

} // namespace pcf
