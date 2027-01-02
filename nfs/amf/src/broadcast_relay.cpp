#include "broadcast_relay.hpp"

#include "sbi_core/json_body.hpp"
#include "sbi_core/multipart.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <charconv>
#include <set>
#include <utility>

#include "n2_notification.hpp"

namespace amf {

using nlohmann::json;
using sbi_core::http2::problem_response;
using sbi_core::http2::Response;
namespace bc = ::ngap::broadcast;

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kMostInfos = 10; // maxItems of every n2MbsSmInfoList

std::optional<std::uint64_t> hex(const std::string& text) {
    std::uint64_t out = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), out, 16);
    return error == std::errc{} && end == text.data() + text.size() ? std::optional(out)
                                                                    : std::nullopt;
}
bc::Plmn plmn_of(const json& in) {
    return {in.at("mcc").get<std::string>(), in.at("mnc").get<std::string>()};
}
std::string text_of(const Bytes& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    for (const auto byte : bytes) {
        out += kDigits[byte >> 4];
        out += kDigits[byte & 0xF];
    }
    return out;
}
Bytes bytes_of(const std::string& text) {
    Bytes out;
    for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(hex(text.substr(i, 2)).value_or(0)));
    }
    return out;
}

// MbsServiceArea of TS 29.571. Throws when it cannot be used.
bc::Area area_of(const json& in) {
    bc::Area out;
    for (const auto& tai : in.value("taiList", json::array())) {
        out.tais.push_back(
            {plmn_of(tai.at("plmnId")), static_cast<std::uint32_t>(hex(tai.at("tac")).value())});
    }
    for (const auto& of_tai : in.value("ncgiList", json::array())) {
        for (const auto& cell : of_tai.at("cellList")) {
            out.cells.push_back({plmn_of(cell.at("plmnId")), hex(cell.at("nrCellId")).value()});
        }
    }
    if (out.tais.empty() && out.cells.empty()) {
        throw std::runtime_error("a service area without a tracking area and without a cell");
    }
    return out;
}

const char* type_of(bc::Kind kind) { // NgapIeType
    return kind == bc::Kind::Done ? "MBS_SES_RSP" : "MBS_SES_FAIL";
}

Response no_context(const std::string& ref) {
    return problem_response(404,
                            "Not Found",
                            "no broadcast session context " + ref,
                            "RESOURCE_URI_STRUCTURE_NOT_FOUND");
}

} // namespace

BroadcastRelay::BroadcastRelay(ngap::GnbAssociationRegistry& gnbs,
                               Settings settings,
                               nf_config::StateMap* kept,
                               sbi_core::http2::TlsConfig tls)
    : gnbs_(gnbs), settings_(settings), kept_(kept), client_(std::move(tls)) {
    client_.set_timeouts(std::chrono::seconds(2), std::chrono::seconds(5));
    if (kept_ != nullptr) { // the gNBs get them again when they are back, gnb_up()
        for (const auto& [ref, text] : kept_->load()) {
            const auto saved = json::parse(text);
            const auto reading = read(saved.at("data"));
            if (!reading.has_value()) {
                throw std::runtime_error("broadcast session context " + ref + ": " +
                                         reading.error());
            }
            contexts_[ref] = {.data = saved.at("data"),
                              .transfer = bytes_of(saved.at("transfer")),
                              .session = reading->session,
                              .areas = reading->areas};
        }
    }
    watcher_ = std::jthread([this](const std::stop_token& stop) { watch(stop); });
}

BroadcastRelay::~BroadcastRelay() {
    watcher_.request_stop();
    changed_.notify_all();
}

tl::expected<BroadcastRelay::Reading, std::string> BroadcastRelay::read(const json& data) {
    try {
        Reading out;
        const auto& id = data.at("mbsSessionId");
        if (!id.contains("tmgi")) {
            return tl::unexpected("a broadcast session is known by its TMGI");
        }
        out.session.plmn = plmn_of(id.at("tmgi").at("plmnId"));
        out.session.service =
            static_cast<std::uint32_t>(hex(id.at("tmgi").at("mbsServiceId")).value());
        if (id.contains("nid")) {
            out.session.nid = hex(id.at("nid")).value();
        }
        if (data.contains("mbsServiceArea") == data.contains("mbsServiceAreaInfoList")) {
            return tl::unexpected("one of mbsServiceArea and mbsServiceAreaInfoList is needed");
        }
        if (data.contains("mbsServiceArea")) {
            out.areas.push_back(area_of(data.at("mbsServiceArea")));
        } else {
            for (const auto& one : data.at("mbsServiceAreaInfoList")) {
                out.areas.push_back(area_of(one.at("mbsServiceArea")));
                out.areas.back().session = one.at("areaSessionId").get<std::uint16_t>();
            }
        }
        return out;
    } catch (const std::exception& e) {
        return tl::unexpected(std::string("the session or its area cannot be used: ") + e.what());
    }
}

bool BroadcastRelay::serves(const ngap::RanNodeInfo& node, const std::vector<bc::Area>& areas) {
    std::set<std::pair<std::string, std::uint64_t>> tais;
    for (const auto& tai : node.tais) {
        tais.emplace(lower_case(tai.at("plmnId")), hex(tai.at("tac")).value_or(0));
    }
    const auto of = [](const bc::Plmn& plmn) {
        return lower_case(json{{"mcc", plmn.mcc}, {"mnc", plmn.mnc}});
    };
    const auto gnb = node.id.value("/gNbId/gNBValue"_json_pointer, std::string());
    const auto bits = node.id.value("/gNbId/bitLength"_json_pointer, 0);
    return std::ranges::any_of(areas, [&](const bc::Area& area) {
        return std::ranges::any_of(
                   area.tais,
                   [&](const auto& tai) { return tais.contains({of(tai.plmn), tai.tac}); }) ||
               std::ranges::any_of(area.cells, [&](const auto& cell) { // 9.3.1.7: gNB, then cell
                   return bits >= 22 && bits <= 32 && hex(gnb) == cell.id >> (36 - bits) &&
                          lower_case(node.id.at("plmnId")) == of(cell.plmn);
               });
    });
}

Bytes BroadcastRelay::setup_of(const Context& context) const {
    const auto& slice = context.data.at("snssai");
    return bc::encode(bc::Message{
        .procedure = bc::kSetup,
        .session = context.session,
        .slice = bc::Slice{.sst = slice.at("sst").get<std::uint8_t>(),
                           .sd = slice.contains("sd") ? std::optional(static_cast<std::uint32_t>(
                                                            hex(slice.at("sd")).value_or(0)))
                                                      : std::nullopt},
        .areas = context.areas,
        .transfer = context.transfer});
}

void BroadcastRelay::release_at(const bc::SessionId& session, const Nodes& nodes) {
    if (nodes.empty()) {
        return;
    }
    gnbs_.send_to([&](const auto& node) { return nodes.contains(lower_case(node.id)); },
                  bc::encode(bc::Message{.procedure = bc::kRelease, .session = session}));
}

void BroadcastRelay::keep(const std::string& ref, const Context& context) {
    if (kept_ != nullptr) {
        kept_->put(ref,
                   json{{"data", context.data}, {"transfer", text_of(context.transfer)}}.dump());
    }
}

void BroadcastRelay::wait(std::unique_lock<std::mutex>& lock, const std::string& ref) {
    const auto it = contexts_.find(ref);
    if (it == contexts_.end() || !it->second.operation.has_value()) {
        return;
    }
    const auto until = std::min(Clock::now() + settings_.first_answer,
                                it->second.operation->until.value_or(Clock::time_point::max()));
    changed_.wait_until(lock, until, [&] {
        const auto now = contexts_.find(ref); // another request can have ended it
        return now == contexts_.end() || !now->second.operation.has_value() ||
               now->second.operation->good > 0 || now->second.operation->waiting.empty();
    });
}

Response BroadcastRelay::answer(Context& context, int status, json data) {
    auto& operation = *context.operation;
    std::vector<sbi_core::multipart::Part> parts{{"application/json", std::nullopt, ""}};
    std::size_t given = 0;
    for (auto& one : operation.answers) {
        if (given == kMostInfos) { // the others follow
            notify(context, {{"n2MbsSmInfoList", json::array({one.info})}}, one.transfer);
            continue;
        }
        const auto id = "n2-" + std::to_string(++given);
        one.info["ngapData"]["contentId"] = id;
        data["n2MbsSmInfoList"].push_back(one.info);
        parts.push_back({"application/vnd.3gpp.ngap",
                         id,
                         std::string(one.transfer.begin(), one.transfer.end())});
    }
    operation.answers.clear();
    operation.replied = true;
    if (operation.waiting.empty()) {
        data["operationStatus"] =
            operation.start ? "MBS_SESSION_START_COMPLETE" : "MBS_SESSION_UPDATE_COMPLETE";
        context.operation.reset();
    }
    if (parts.size() == 1) {
        return Response::json(status, data.dump());
    }
    parts.front().body = data.dump();
    auto encoded = sbi_core::multipart::encode(parts);
    Response out;
    out.status = status;
    out.headers.emplace("content-type", encoded.content_type_header);
    out.body = std::move(encoded.body);
    return out;
}

Response BroadcastRelay::create(const json& data,
                                const Bytes& transfer,
                                const std::function<std::string(const std::string&)>& location) {
    const auto reading = read(data);
    if (!reading.has_value()) {
        return problem_response(400, "Bad Request", reading.error(), "MANDATORY_IE_INCORRECT");
    }
    if (data.at("n2MbsSmInfo").at("ngapIeType") != "MBS_SES_REQ" || transfer.empty()) {
        return problem_response(400,
                                "Bad Request",
                                "n2MbsSmInfo is not an MBS_SES_REQ with its binary part",
                                "MANDATORY_IE_INCORRECT");
    }
    Context context{.data = data,
                    .transfer = transfer,
                    .session = reading->session,
                    .areas = reading->areas,
                    .operation = Operation{}};
    if (data.contains("maxResponseTime")) {
        context.operation->until =
            Clock::now() + std::chrono::seconds(data.at("maxResponseTime").get<int>());
    }
    const auto request = setup_of(context);
    if (request.empty()) {
        return problem_response(400,
                                "Bad Request",
                                "the session cannot be written as an NGAP message",
                                "MANDATORY_IE_INCORRECT");
    }

    // One context for a session, or for a session and an area session (5.6.2.2). An MB-SMF that
    // asks again has not got the answer, so the earlier one goes.
    const auto same = [&](const Context& other) {
        return other.session == context.session &&
               std::ranges::any_of(other.areas, [&](const bc::Area& theirs) {
                   return std::ranges::any_of(context.areas, [&](const bc::Area& ours) {
                       return !theirs.session.has_value() || !ours.session.has_value() ||
                              theirs.session == ours.session;
                   });
               });
    };
    const auto ref = sbi_core::generate_uuid_v4();
    Nodes earlier;
    {
        const std::lock_guard lock(mutex_);
        for (auto it = contexts_.begin(); it != contexts_.end();) {
            if (!same(it->second)) {
                ++it;
                continue;
            }
            earlier.merge(it->second.nodes);
            if (kept_ != nullptr) {
                kept_->remove(it->first);
            }
            it = contexts_.erase(it);
        }
        if (contexts_.size() >= settings_.most) {
            return problem_response(500,
                                    "Internal Server Error",
                                    "too many broadcast sessions",
                                    "INSUFFICIENT_RESOURCES");
        }
        contexts_[ref] = context;
    }
    changed_.notify_all();
    release_at(context.session, earlier);

    const auto sent = gnbs_.send_to(
        [&](const ngap::RanNodeInfo& node) {
            if (!serves(node, context.areas)) {
                return false;
            }
            const std::lock_guard lock(mutex_);
            const auto it = contexts_.find(ref);
            if (it == contexts_.end()) {
                return false;
            }
            const auto key = lower_case(node.id);
            it->second.operation->waiting[key] = node.id;
            return it->second.nodes.emplace(key, node.id).second; // false: gnb_up() was first
        },
        request);

    std::unique_lock lock(mutex_);
    wait(lock, ref);
    const auto it = contexts_.find(ref);
    if (it == contexts_.end()) {
        return problem_response(500,
                                "Internal Server Error",
                                "the session has ended meanwhile",
                                "UNSPECIFIED_NF_FAILURE");
    }
    auto& now = it->second;
    spdlog::info("amf: broadcast session {:06x}: asked {} gNBs, {} say yes until now, {} silent",
                 now.session.service,
                 sent,
                 now.operation->good,
                 now.operation->waiting.size());
    if (now.operation->good == 0) {
        const auto asked = now.nodes;
        const bool silent = !now.operation->waiting.empty();
        contexts_.erase(it);
        lock.unlock();
        release_at(context.session, asked);
        return silent ? problem_response(504,
                                         "Gateway Timeout",
                                         "no base station has answered",
                                         "TIMED_OUT_REQUEST")
                      : problem_response(500,
                                         "Internal Server Error",
                                         sent == 0 ? "no base station serves this area"
                                                   : "no base station can broadcast the session",
                                         "INSUFFICIENT_RESOURCES");
    }
    keep(ref, now);
    auto out = answer(now, 201, {{"mbsSessionId", now.data.at("mbsSessionId")}});
    out.headers.emplace("location", location(ref));
    return out;
}

Response
BroadcastRelay::update(const std::string& ref, const json& changes, const Bytes& transfer) {
    Context after;
    Nodes before;
    {
        const std::lock_guard lock(mutex_);
        const auto it = contexts_.find(ref);
        if (it == contexts_.end()) {
            return no_context(ref);
        }
        after = it->second;
        before = after.nodes;
    }
    const bool new_area =
        changes.contains("mbsServiceArea") || changes.contains("mbsServiceAreaInfoList");
    if (new_area) {
        after.data.erase("mbsServiceArea");
        after.data.erase("mbsServiceAreaInfoList");
    }
    for (const auto* name : {"mbsServiceArea", "mbsServiceAreaInfoList", "notifyUri"}) {
        if (changes.contains(name)) {
            after.data[name] = changes.at(name);
        }
    }
    const auto reading = read(after.data);
    if (!reading.has_value()) {
        return problem_response(400, "Bad Request", reading.error(), "OPTIONAL_IE_INCORRECT");
    }
    after.areas = reading->areas;
    const bool new_transfer = changes.contains("n2MbsSmInfo");
    if (new_transfer &&
        (changes.at("n2MbsSmInfo").at("ngapIeType") != "MBS_SES_REQ" || transfer.empty())) {
        return problem_response(400,
                                "Bad Request",
                                "n2MbsSmInfo is not an MBS_SES_REQ with its binary part",
                                "OPTIONAL_IE_INCORRECT");
    }
    if (new_transfer) {
        after.transfer = transfer;
    }
    after.operation = Operation{.start = false};
    if (changes.contains("maxResponseTime")) {
        after.operation->until =
            Clock::now() + std::chrono::seconds(changes.at("maxResponseTime").get<int>());
    }
    const auto setup = setup_of(after);
    const auto modification =
        bc::encode(bc::Message{.procedure = bc::kModification,
                               .session = after.session,
                               .areas = new_area ? after.areas : std::vector<bc::Area>{},
                               .transfer = new_transfer ? after.transfer : Bytes{}});
    if (setup.empty() || modification.empty()) {
        return problem_response(400,
                                "Bad Request",
                                "the session cannot be written as an NGAP message",
                                "OPTIONAL_IE_INCORRECT");
    }
    // The gNBs that the MB-SMF names have lost the session (TS 23.527 8.3.2.3): only they are
    // asked.
    std::set<std::string> named;
    for (const auto& node : changes.value("ranIdList", json::array())) {
        named.insert(lower_case(node));
        after.nodes.erase(lower_case(node));
        before.erase(lower_case(node));
    }
    const bool silent = changes.value("noNgapSignallingInd", false);
    const bool all = new_area || (new_transfer && changes.value("n2MbsInfoChangeInd", true));
    {
        const std::lock_guard lock(mutex_);
        const auto it = contexts_.find(ref);
        if (it == contexts_.end()) {
            return no_context(ref);
        }
        it->second = after;
        keep(ref, after);
    }
    changed_.notify_all();

    Nodes gone;
    const auto ask = [&](const ngap::RanNodeInfo& node, bool new_one) {
        const auto key = lower_case(node.id);
        if (before.contains(key) == new_one || !serves(node, after.areas) ||
            (!named.empty() && !named.contains(key))) {
            return false;
        }
        const std::lock_guard lock(mutex_);
        const auto it = contexts_.find(ref);
        if (it == contexts_.end() || !it->second.operation.has_value()) {
            return false;
        }
        it->second.operation->waiting[key] = node.id;
        it->second.nodes.emplace(key, node.id);
        return true;
    };
    std::size_t sent = 0;
    if (!silent) {
        sent += gnbs_.send_to([&](const auto& node) { return ask(node, true); }, setup);
        if (all && named.empty()) {
            sent += gnbs_.send_to([&](const auto& node) { return ask(node, false); }, modification);
        }
        if (new_area) {
            gnbs_.send_to(
                [&](const ngap::RanNodeInfo& node) {
                    const auto key = lower_case(node.id);
                    if (!before.contains(key) || serves(node, after.areas)) {
                        return false;
                    }
                    gone.emplace(key, node.id);
                    return true;
                },
                bc::encode(bc::Message{.procedure = bc::kRelease, .session = after.session}));
        }
    }

    std::unique_lock lock(mutex_);
    if (const auto it = contexts_.find(ref); it != contexts_.end()) {
        for (const auto& [key, node] : gone) {
            it->second.nodes.erase(key);
        }
    }
    wait(lock, ref);
    const auto it = contexts_.find(ref);
    if (it == contexts_.end()) {
        return no_context(ref);
    }
    spdlog::info("amf: broadcast session {:06x} changed: asked {} gNBs, released at {}",
                 after.session.service,
                 sent,
                 gone.size());
    if (!it->second.operation.has_value() ||
        (it->second.operation->answers.empty() && !it->second.operation->waiting.empty())) {
        if (it->second.operation.has_value()) {
            it->second.operation->replied = true;
        }
        Response none;
        none.status = 204;
        return none;
    }
    return answer(it->second, 200, json::object());
}

Response BroadcastRelay::release(const std::string& ref) {
    Context ended;
    {
        const std::lock_guard lock(mutex_);
        const auto it = contexts_.find(ref);
        if (it == contexts_.end()) {
            return no_context(ref);
        }
        ended = std::move(it->second);
        contexts_.erase(it);
        if (kept_ != nullptr) {
            kept_->remove(ref);
        }
    }
    changed_.notify_all();
    release_at(ended.session, ended.nodes);
    Response done;
    done.status = 204;
    return done;
}

bool BroadcastRelay::from_gnb(const json& node, const Bytes& pdu) {
    const auto message = bc::read(pdu);
    if (!message.has_value() ||
        (message->kind == bc::Kind::Request) != (message->procedure == bc::kReleaseRequired)) {
        return false;
    }
    if (message->procedure == bc::kRelease) {
        return true; // it has stopped
    }
    const auto key = lower_case(node);
    bool release = false;
    {
        const std::lock_guard lock(mutex_);
        for (auto it = contexts_.begin(); it != contexts_.end(); ++it) {
            auto& [ref, context] = *it;
            if (context.session != message->session || !context.nodes.contains(key)) {
                continue;
            }
            if (message->procedure == bc::kReleaseRequired) { // TS 23.247 7.3.6
                spdlog::warn("amf: gNB {} cannot broadcast session {:06x} any longer",
                             node.dump(),
                             context.session.service);
                release = true;
                context.nodes.erase(key);
                json news{{"operationEvents",
                           {{{"opEventType", "NG_RAN_EVENT"},
                             {"ngranFailureEventList",
                              {{{"ngranId", node},
                                {"ngranFailureIndication", "NG_RAN_REQUIRED_RELEASE"}}}}}}}};
                if (context.operation.has_value()) {
                    context.operation->waiting.erase(key);
                }
                if (context.nodes.empty()) {
                    news["releasedInd"] = true;
                }
                notify(context, news);
                if (context.nodes.empty()) {
                    if (kept_ != nullptr) {
                        kept_->remove(ref);
                    }
                    contexts_.erase(it);
                }
                break;
            }
            const bool good = message->kind == bc::Kind::Done;
            if (!good) {
                spdlog::warn("amf: gNB {} refuses broadcast session {:06x}, NGAP procedure {}",
                             node.dump(),
                             context.session.service,
                             message->procedure);
                if (message->procedure == bc::kSetup) {
                    context.nodes.erase(key);
                }
            }
            json info{{"ngapIeType", type_of(message->kind)},
                      {"ngapData", {{"contentId", "n2"}}},
                      {"ranId", node}};
            json news = json::object();
            if (!message->transfer.empty()) {
                news["n2MbsSmInfoList"] = json::array({info});
            }
            if (!context.operation.has_value() ||
                context.operation->waiting.erase(key) == 0) { // after a restart of the gNB
                if (!news.empty()) {
                    notify(context, news, message->transfer);
                }
                break;
            }
            auto& operation = *context.operation;
            operation.good += good ? 1 : 0;
            if (!operation.replied) {
                if (!message->transfer.empty()) {
                    operation.answers.push_back({info, message->transfer});
                }
                break;
            }
            if (operation.waiting.empty()) {
                news["operationStatus"] =
                    operation.start ? "MBS_SESSION_START_COMPLETE" : "MBS_SESSION_UPDATE_COMPLETE";
                context.operation.reset();
            }
            if (!news.empty()) {
                notify(context, news, message->transfer);
            }
            break;
        }
    }
    changed_.notify_all();
    if (release) {
        release_at(message->session, {{key, node}});
    }
    return true;
}

void BroadcastRelay::gnb_up(const json& node) {
    const auto key = lower_case(node);
    std::vector<std::pair<std::string, Context>> all;
    {
        const std::lock_guard lock(mutex_);
        for (auto& [ref, context] : contexts_) {
            context.nodes.erase(key);
            all.emplace_back(ref, context);
        }
    }
    for (const auto& [ref, context] : all) {
        const auto sent = gnbs_.send_to(
            [&](const ngap::RanNodeInfo& one) {
                if (lower_case(one.id) != key || !serves(one, context.areas)) {
                    return false;
                }
                const std::lock_guard lock(mutex_);
                const auto it = contexts_.find(ref);
                return it != contexts_.end() && it->second.nodes.emplace(key, node).second;
            },
            setup_of(context));
        if (sent != 0) {
            spdlog::info("amf: broadcast session {:06x} set up at gNB {}, which is new here",
                         context.session.service,
                         node.dump());
        }
    }
}

std::size_t BroadcastRelay::count() {
    const std::lock_guard lock(mutex_);
    return contexts_.size();
}

void BroadcastRelay::notify(const Context& context, json news, const Bytes& transfer) {
    news["mbsSessionId"] = context.data.at("mbsSessionId");
    if (!transfer.empty()) {
        news["n2MbsSmInfoList"][0]["ngapData"]["contentId"] = "n2";
    }
    const auto uri = context.data.at("notifyUri").get<std::string>();
    if (!worker_.try_post([this, uri, news, transfer] { post_n2(client_, uri, news, transfer); })) {
        spdlog::error("amf: too many notifications about broadcasts wait, one to {} is lost", uri);
    }
}

void BroadcastRelay::watch(const std::stop_token& stop) {
    std::unique_lock lock(mutex_);
    while (!stop.stop_requested()) {
        auto next = Clock::now() + std::chrono::seconds(1); // also sees a new operation
        for (auto& [ref, context] : contexts_) {
            auto& operation = context.operation;
            if (!operation.has_value() || !operation->until.has_value()) {
                continue;
            }
            if (!operation->replied) { // the request itself waits no longer than this
                next = std::min(next, Clock::now() + std::chrono::milliseconds(100));
                continue;
            }
            if (*operation->until > Clock::now()) {
                next = std::min(next, *operation->until);
                continue;
            }
            json silent = json::array();
            for (const auto& [key, node] : operation->waiting) {
                silent.push_back(
                    {{"ngranId", node}, {"ngranFailureIndication", "NG_RAN_NOT_REACHABLE"}});
            }
            json news{{"operationStatus",
                       operation->start ? "MBS_SESSION_START_INCOMPLETE"
                                        : "MBS_SESSION_UPDATE_INCOMPLETE"}};
            news["operationEvents"] =
                json::array({{{"opEventType", "NG_RAN_EVENT"}, {"ngranFailureEventList", silent}}});
            notify(context, news);
            operation.reset();
        }
        changed_.wait_until(lock, stop, next, [] { return false; }); // until `next` or the end
    }
}

} // namespace amf
