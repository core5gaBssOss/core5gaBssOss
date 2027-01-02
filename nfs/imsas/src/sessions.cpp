#include "sessions.hpp"

#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cctype>
#include <ranges>
#include <set>
#include <utility>

#include "channels.hpp"

namespace imsas {
namespace {

using nlohmann::json;

constexpr int kMostTries = 20; // a phone that is busy with another offer, once a second

Refusal wrong(const std::string& why, const std::string& pointer) {
    return {.status = 400, .cause = "MANDATORY_IE_INCORRECT", .detail = why, .pointer = pointer};
}
std::string upper(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}
std::string lower(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}
std::string new_id() { // a key of mediaInstructionSet has 32 characters at most
    auto id = sbi_core::generate_uuid_v4();
    std::erase(id, '-');
    return id;
}
const json& para_of(const json& info) {
    return info.at("dcMediaParas").at(0);
}
bool is_bootstrap(const json& info) {
    return para_of(info).at("dcType") == "BDC";
}
std::string port_of(const std::string& media) {
    const auto from = media.find(' ') + 1;
    return media.substr(from, media.find(' ', from) - from);
}

} // namespace

Sessions::Sessions(Calls& calls, Needs needs, std::size_t most)
    : calls_(calls), needs_(std::move(needs)), most_(most) {
    calls_.on_ended([this](const Calls::Ended& what) { ended(what); });
}

std::size_t Sessions::size() const {
    const std::scoped_lock lock(mutex_);
    return sessions_.size();
}

void Sessions::post(std::function<void()> job) {
    if (!needs_.later(job)) { // no room now
        const std::scoped_lock lock(mutex_);
        delayed_.emplace_back(needs_.now() + std::chrono::seconds(1), std::move(job));
    }
}

void Sessions::tick() {
    std::vector<std::function<void()>> ready;
    {
        const std::scoped_lock lock(mutex_);
        const auto now = needs_.now();
        std::erase_if(delayed_, [&](auto& one) {
            if (one.first > now) {
                return false;
            }
            ready.push_back(std::move(one.second));
            return true;
        });
    }
    for (auto& job : ready) {
        post(std::move(job));
    }
}

// --- what a consumer asks for ---

std::optional<Refusal>
Sessions::plan(const Session& session, const json& wanted, Job& job, bool create) const {
    std::set<std::string> there;
    for (std::size_t i = 0; i < wanted.size(); ++i) {
        const auto at = "/mediaInfoSet/" + std::to_string(i);
        auto info = wanted[i];
        if (create) {
            info["mediaCorrectionId"] = new_id(); // 5.4.2.2.2 step 2a
        }
        const auto id = info.at("mediaCorrectionId").get<std::string>();
        if (id.empty() || id.size() > 32 || !std::ranges::all_of(id, [](unsigned char c) {
                return std::isalnum(c) != 0 || c == '-' || c == '_';
            })) {
            return wrong("1 to 32 letters, digits, '-' and '_'", at + "/mediaCorrectionId");
        }
        if (!there.insert(id).second) {
            return Refusal{.status = 409,
                           .cause = "MEDIA_CORRELATION_ID_CONFLICT",
                           .detail = "two media " + id,
                           .pointer = at + "/mediaCorrectionId"};
        }
        if (const auto old = session.media.find(id); old != session.media.end()) {
            if (old->second.info != info) {
                return Refusal{.status = 403,
                               .cause = "MODIFICATION_NOT_ALLOWED",
                               .detail = "a media cannot be changed: take it away and add another",
                               .pointer = at};
            }
            continue;
        }
        if (info.at("mediaType") != "DC") {
            return wrong("only data channels can be added", at + "/mediaType");
        }
        if (!info.contains("dcMediaParas") || info.at("dcMediaParas").size() != 1) {
            return wrong("one entry for each media", at + "/dcMediaParas");
        }
        const auto& para = para_of(info);
        const auto in = at + "/dcMediaParas/0";
        const auto type = para.at("dcType").get<std::string>();
        const auto kind = type == "BDC" ? "BDC" : para.value("adcType", "");
        if (kind != "BDC" && kind != "P2P" && kind != "P2A" && kind != "P2A2P") {
            return wrong("BDC, or ADC with adcType P2P, P2A or P2A2P", in);
        }
        if (kind != "BDC") {
            if (!para.contains("appBindingInfo")) {
                return wrong("which application is it?", in + "/appBindingInfo");
            }
            for (const auto& stream :
                 para.at("appBindingInfo").value("appDcInfoList", json::array())) {
                const auto number = stream.at("streamId").get<std::int64_t>();
                if (number < 1000 || number > 65534) {
                    return wrong("streams of applications are 1000 to 65534",
                                 in + "/appBindingInfo/appDcInfoList");
                }
            }
        }
        const bool has_server = para.contains("mdc2EndpointInfo") &&
                                para.at("mdc2EndpointInfo").contains("mdc2EndpointDcAs");
        if ((kind == "P2A" || kind == "P2A2P") && !has_server) {
            return wrong("where is the application?", in + "/mdc2EndpointInfo");
        }

        Media media{.info = info, .legs = {}, .context = {}, .terminations = {}, .offers = {}};
        std::set<std::string> targets;
        for (const auto& one : para.value("targetIds", json::array())) {
            for (const char* name : {"callingIdentity", "calledIdentity"}) {
                if (one.contains(name)) {
                    targets.insert(one.at(name).get<std::string>());
                }
            }
        }
        if (para.contains("targetId")) {
            targets.insert(para.at("targetId").get<std::string>());
        }
        if (targets.empty()) {
            if (kind == "P2A") {
                targets.insert(session.user);
            } else if (kind == "BDC") {
                targets.insert(session.user);
                if (create) { // AG.2.2.1 step 7: both are invited
                    targets.insert(session.calling);
                }
            } else {
                targets = {session.calling, session.called};
            }
        }
        for (const auto& target : targets) {
            const auto leg = std::ranges::find(session.legs, target, &Leg::user);
            if (leg == session.legs.end()) {
                return wrong(target + " is not in this session", in + "/targetIds");
            }
            media.legs.push_back(static_cast<std::size_t>(leg - session.legs.begin()));
        }
        if ((kind == "P2P" || kind == "P2A2P") && media.legs.size() != 2) {
            return wrong("this type needs both users", in + "/targetIds");
        }
        job.adds.emplace(id, std::move(media));
    }
    for (const auto& [id, media] : session.media) {
        if (!there.contains(id)) {
            job.removes.emplace(id, media);
        }
    }
    if (!job.adds.empty() && !job.removes.empty()) { // one of them could fail
        return Refusal{.status = 403,
                       .cause = "MODIFICATION_NOT_ALLOWED",
                       .detail = "one change adds media or takes some away, not both",
                       .pointer = "/mediaInfoSet"};
    }
    const auto keeps_application = std::ranges::any_of(
        wanted, [](const json& one) { return one.contains("dcMediaParas") && !is_bootstrap(one); });
    if (keeps_application && std::ranges::any_of(job.removes, [](const auto& one) {
            return is_bootstrap(one.second.info);
        })) {
        return Refusal{.status = 422,
                       .cause = "BDC_REMOVAL_NOT_ALLOWED",
                       .detail = "the session still has an application data channel",
                       .pointer = "/mediaInfoSet"};
    }
    return std::nullopt;
}

json Sessions::shown_media(const Media& media, const Session& session, bool with_mf) const {
    auto out = media.info;
    if (!with_mf || media.terminations.size() != media.legs.size()) {
        return out;
    }
    // Each phone has its own way through the MF, so each gets an entry.
    const auto para = para_of(media.info);
    out["dcMediaParas"] = json::array();
    for (std::size_t i = 0; i < media.legs.size(); ++i) {
        auto one = para;
        one.erase("targetIds");
        one["targetId"] = session.legs.at(media.legs[i]).user;
        const auto& dc = media.terminations[i].at("medias").at(0).at("dcMedia");
        if (dc.contains("mdc2Info") && dc.at("mdc2Info").contains("localMdc2Endpoint")) {
            one["mdc2EndpointInfo"]["mdc2EndpointMf"] = dc.at("mdc2Info").at("localMdc2Endpoint");
        }
        out["dcMediaParas"].push_back(std::move(one));
    }
    return out;
}

json Sessions::shown(const Session& session) const {
    json out{{"sessionInfo", {{"callingId", session.calling}, {"calledId", session.called}}},
             {"mediaInfoSet", json::array()}};
    for (const auto& id : session.order) {
        if (const auto it = session.media.find(id); it != session.media.end()) {
            out["mediaInfoSet"].push_back(shown_media(it->second, session, false));
        }
    }
    if (!session.uri.empty()) {
        out["notifUri"] = session.uri;
        out["notifCorrelationId"] = session.correlation;
    }
    return out;
}

tl::expected<Sessions::Created, Refusal> Sessions::create(const json& wanted) {
    const auto& who = wanted.at("sessionInfo");
    const auto id = sbi_core::generate_uuid_v4();
    Session session;
    session.own = true;
    session.busy = true;
    session.calling = who.at("callingId").get<std::string>();
    session.called = who.at("calledId").get<std::string>();
    session.user = session.called;
    session.uri = wanted.value("notifUri", "");
    session.correlation = wanted.value("notifCorrelationId", "");
    session.legs = {{.call = id, .served = true, .user = session.called},
                    {.call = id + "-b", .served = true, .user = session.calling}};
    const auto job = std::make_shared<Job>();
    job->session = id;
    job->create = true;
    if (auto no = plan(session, wanted.at("mediaInfoSet"), *job, true)) {
        return tl::unexpected(std::move(*no));
    }
    for (const auto& [name, media] : job->adds) {
        for (const auto leg : media.legs) {
            const auto& user = session.legs[leg].user;
            if (!needs_.scscf(user)) {
                return tl::unexpected(Refusal{.status = 404,
                                              .cause = "SESSION_NOT_FOUND",
                                              .detail = user + " is not registered here",
                                              .pointer = {}});
            }
        }
        session.order.push_back(name);
    }
    auto as_it_will_be = session;
    as_it_will_be.media = job->adds;
    Created out{.id = id, .info = shown(as_it_will_be)};
    out.info["sessionId"] = id;
    {
        const std::scoped_lock lock(mutex_);
        if (sessions_.size() >= most_) {
            return tl::unexpected(Refusal{.status = 503,
                                          .cause = "NF_CONGESTION",
                                          .detail = "too many sessions",
                                          .pointer = {}});
        }
        sessions_.emplace(id, std::move(session));
    }
    post([this, job] { run(job); });
    return out;
}

tl::expected<json, Refusal> Sessions::get(const std::string& id) const {
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = sessions_.find(id); it != sessions_.end()) {
            auto out = shown(it->second);
            out["sessionId"] = id;
            return out;
        }
    }
    const auto call = calls_.known(id);
    if (!call) {
        return tl::unexpected(Refusal{.status = 404,
                                      .cause = "SESSION_NOT_FOUND",
                                      .detail = "there is no such session",
                                      .pointer = {}});
    }
    const auto& about = call->about;
    return json{{"sessionInfo",
                 {{"callingId", call->originating ? about.user : about.calling},
                  {"calledId", call->originating ? about.called : about.user}}},
                {"mediaInfoSet", json::array()},
                {"sessionId", id}};
}

tl::expected<std::optional<json>, Refusal> Sessions::put(const std::string& id,
                                                         const json& wanted) {
    const auto before = get(id);
    if (!before) {
        return tl::unexpected(before.error());
    }
    if (wanted.at("sessionInfo") != before->at("sessionInfo")) {
        return tl::unexpected(Refusal{.status = 403,
                                      .cause = "MODIFICATION_NOT_ALLOWED",
                                      .detail = "the users of a session stay",
                                      .pointer = "/sessionInfo"});
    }
    const auto call = calls_.known(id);
    const auto job = std::make_shared<Job>();
    job->session = id;
    std::optional<json> out;
    {
        const std::scoped_lock lock(mutex_);
        auto it = sessions_.find(id);
        Session fresh;
        if (it == sessions_.end()) {
            if (!call || sessions_.size() >= most_) {
                return tl::unexpected(Refusal{.status = call ? 503 : 404,
                                              .cause = call ? "NF_CONGESTION" : "SESSION_NOT_FOUND",
                                              .detail = call ? "too many sessions" : "it is over",
                                              .pointer = {}});
            }
            fresh.calling = before->at("sessionInfo").at("callingId").get<std::string>();
            fresh.called = before->at("sessionInfo").at("calledId").get<std::string>();
            fresh.user = call->about.user;
            fresh.legs = {{.call = id, .served = true, .user = fresh.user, .running = true},
                          {.call = id,
                           .served = false,
                           .user = call->originating ? fresh.called : fresh.calling,
                           .running = true}};
        }
        auto& session = it == sessions_.end() ? fresh : it->second;
        if (session.busy) {
            return tl::unexpected(Refusal{.status = 403,
                                          .cause = "MODIFICATION_NOT_ALLOWED",
                                          .detail = "the last change is not done yet",
                                          .pointer = {}});
        }
        if (auto no = plan(session, wanted.at("mediaInfoSet"), *job, false)) {
            return tl::unexpected(std::move(*no));
        }
        // AG.2.1.1 step 4: what is there already is refused.
        for (const auto& [name, media] : job->adds) {
            const bool taken = call && std::ranges::any_of(call->open, [&](const Channel& open) {
                                   return is_bootstrap(media.info) && open.bootstrap;
                               });
            if (taken) {
                return tl::unexpected(Refusal{.status = 403,
                                              .cause = "MODIFICATION_NOT_ALLOWED",
                                              .detail = "the call has a bootstrap data channel",
                                              .pointer = "/mediaInfoSet"});
            }
        }
        session.uri = wanted.value("notifUri", "");
        session.correlation = wanted.value("notifCorrelationId", "");
        for (const auto& [name, media] : job->adds) {
            session.order.push_back(name);
        }
        auto will_be = session;
        will_be.media.insert(job->adds.begin(), job->adds.end());
        for (const auto& [name, media] : job->removes) {
            will_be.media.erase(name);
        }
        out = shown(will_be);
        (*out)["sessionId"] = id;
        session.busy = !job->adds.empty() || !job->removes.empty();
        if (!session.busy) {
            if (it == sessions_.end()) {
                sessions_.emplace(id, std::move(fresh));
            }
            return out;
        }
        if (it == sessions_.end()) {
            sessions_.emplace(id, std::move(fresh));
        }
    }
    post([this, job] { run(job); });
    return job->adds.empty() ? std::nullopt : out;
}

std::optional<Refusal> Sessions::remove(const std::string& id) {
    Session session;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = sessions_.find(id);
        if (it == sessions_.end()) {
            return Refusal{.status = 404,
                           .cause = "SESSION_NOT_FOUND",
                           .detail = "there is no such session",
                           .pointer = {}};
        }
        if (!it->second.own) { // 5.4.2.1: only one with standalone data channel media
            return Refusal{.status = 403,
                           .cause = "MODIFICATION_NOT_ALLOWED",
                           .detail = "phones started this call",
                           .pointer = {}};
        }
        session = it->second;
    }
    ended({.session = id}); // tells everybody, and frees the media
    for (const auto& leg : session.legs) {
        calls_.stop(leg.call);
    }
    return std::nullopt;
}

// --- the DCSF ---

void Sessions::run(const JobRef& job) {
    std::string user;
    json note;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = sessions_.find(job->session);
        if (it == sessions_.end()) {
            return;
        }
        if (job->adds.empty()) { // nothing to decide
            return post([this, job] { advance(job); });
        }
        const auto& session = it->second;
        user = session.user;
        auto media = json::array();
        for (const auto& [id, one] : job->adds) {
            auto info = one.info;
            auto targets = json::array();
            for (const auto leg : one.legs) { // told even when the consumer left it to us
                const auto& who = session.legs[leg].user;
                targets.push_back(
                    {{who == session.calling ? "callingIdentity" : "calledIdentity", who}});
            }
            info["dcMediaParas"][0]["targetIds"] = std::move(targets);
            media.push_back(std::move(info));
        }
        const auto call_case = session.own                       ? "EXTERNAL_INITIATED_IMS_SESSION"
                               : session.user == session.calling ? "ORIGINATING_IMS_SESSION"
                                                                 : "TERMINATING_IMS_SESSION";
        note = {
            {"notificationEvent",
             {{"eventType", job->create ? "EXTERNAL_SESSION_CREATE" : "EXTERNAL_SESSION_UPDATE"},
              {"eventInitiator", "EXTERNAL_PARTY"}}},
            {"sessionId", job->session},
            {"sessionInfo",
             {{"callingIdentity", session.calling},
              {"calledIdentity", session.called},
              {"sessionCase", call_case}}},
            {"mediaInfoSet", std::move(media)}};
        asked_[job->session] = job;
    }
    const bool taken = needs_.ask(user, note);
    {
        const std::scoped_lock lock(mutex_);
        asked_.erase(job->session);
    }
    if (!taken) {
        job->failure = "the DCSF does not allow it";
    } else if (std::ranges::any_of(job->adds,
                                   [](const auto& one) { return one.second.context.empty(); })) {
        job->failure = "the DCSF or the MF gives no media for it";
    }
    if (!job->failure.empty()) {
        return finish(job);
    }
    advance(job);
}

std::optional<tl::expected<json, Refusal>> Sessions::instruct(const std::string& id,
                                                              const json& data) {
    JobRef job;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = asked_.find(id);
        if (it == asked_.end()) {
            return std::nullopt;
        }
        job = it->second;
    }
    // From here on only the DCSF's requests touch the job, and they come one after the other.
    auto answer = data;
    for (const auto& [key, one] : data.at("mediaInstructionSet").items()) {
        const auto pointer = json::json_pointer("/mediaInstructionSet") / key;
        const auto refuse = [&](const std::string& why, const char* where) {
            return tl::unexpected(wrong(why, (pointer / where).to_string()));
        };
        const auto it = job->adds.find(key);
        if (it == job->adds.end()) { // mediaId is null here, so the key has to say it
            return refuse("the key is no mediaCorrectionId of this change", "mediaId");
        }
        auto& media = it->second;
        if (one.value("mediaInstruction", "") != "ORIGINATE_MEDIA" ||
            !one.contains("dcMediaSpecification")) {
            return refuse("only ORIGINATE_MEDIA with its dcMediaSpecification", "mediaInstruction");
        }
        if (!media.context.empty()) {
            continue;
        }
        const auto& spec = one.at("dcMediaSpecification");
        const auto mode = spec.at("mediaProxyConfig").get<std::string>();
        // TS 29.176 5.2.2.2: one termination for each phone.
        json wanted{{"terminations", json::array()}};
        for (std::size_t i = 0; i < media.legs.size(); ++i) {
            json dc{{"mediaProxyConfig", mode}, {"streams", spec.at("streams")}};
            if (spec.contains("replaceHttpUrls")) {
                dc["replaceHttpUrl"] = spec.at("replaceHttpUrls");
            }
            if (spec.contains("mdc1EndpointDcsf")) {
                dc["mdc1Info"] = {{"remoteMdc1Endpoint", spec.at("mdc1EndpointDcsf")}};
            }
            if (spec.contains("mdc2EndpointInfo")) {
                const auto& info = spec.at("mdc2EndpointInfo");
                dc["mdc2Info"] = json::object();
                if (info.contains("mdc2Protocol")) {
                    dc["mdc2Info"]["mdc2Protocol"] = info.at("mdc2Protocol");
                }
                if (info.contains("mdc2EndpointDcAs")) {
                    dc["mdc2Info"]["remoteMdc2Endpoint"] = info.at("mdc2EndpointDcAs");
                }
            }
            wanted["terminations"].push_back({{"terminationId", ""},
                                              {"medias",
                                               json::array({{{"mediaId", std::to_string(i + 1)},
                                                             {"mediaResourceType", "DC"},
                                                             {"dcMedia", std::move(dc)}}})}});
        }
        const auto made = needs_.mf("POST", "/contexts", wanted);
        if (!made || made->status != 201 || made->location.empty() || !made->body.is_object() ||
            !made->body.contains("terminations") ||
            made->body.at("terminations").size() != media.legs.size()) {
            spdlog::warn("imsas: the MF gives no media for session {}: {}",
                         id,
                         made ? made->body.dump().substr(0, 300) : "no answer");
            return tl::unexpected(Refusal{.status = 500,
                                          .cause = "SYSTEM_FAILURE",
                                          .detail = "the MF gives no media",
                                          .pointer = pointer.to_string()});
        }
        media.context = made->location;
        try {
            media.terminations = made->body.at("terminations");
            for (std::size_t i = 0; i < media.legs.size(); ++i) {
                const auto& its = media.terminations[i].at("medias").at(0);
                const auto& dc = its.at("dcMedia");
                const auto& at = its.at("localMbEndpoint");
                // With "UDP Proxy" the phone has its DTLS with the application itself.
                const auto& security = mode == "UDP_PROXY"
                                           ? spec.at("mdc2EndpointInfo").at("mdc2EndpointDcAs")
                                           : dc.at("localDcEndpoint");
                ChannelMedia text;
                text.ip = at.at("ip").at("ipv4Addr").get<std::string>();
                text.port = at.at("portNumber").get<std::uint16_t>();
                text.sctp_port = security.value("sctpPort", std::uint16_t{5000});
                text.fingerprints = security.value("fingerprints", std::vector<std::string>{});
                text.tls_id = security.value("tlsId", "");
                text.setup = lower(security.value("securitySetup", "ACTPASS"));
                for (const auto& [number, stream] : spec.at("streams").items()) {
                    ChannelMedia::Stream channel;
                    channel.id = stream.at("streamId").get<std::uint32_t>();
                    // TS 26.114 6.2.10.1: bootstrap data channels are "http".
                    channel.subprotocol =
                        channel.id < 1000 ? "http" : stream.value("subprotocol", std::string());
                    channel.ordered = stream.value("order", true);
                    if (stream.contains("maxRetry")) {
                        channel.max_retry = stream.at("maxRetry").get<std::uint32_t>();
                    } else if (stream.contains("maxTime")) {
                        channel.max_time = stream.at("maxTime").get<std::uint32_t>();
                    }
                    text.streams.push_back(std::move(channel));
                }
                if (spec.contains("appBindingInfo")) {
                    text.application =
                        spec.at("appBindingInfo").at("applicationId").get<std::string>();
                }
                text.with_server = spec.contains("mdc2EndpointInfo");
                media.offers[media.legs[i]] = to_text(text);
            }
            auto& back = answer["mediaInstructionSet"][key]["dcMediaSpecification"];
            const auto& dc = media.terminations[0].at("medias").at(0).at("dcMedia");
            if (dc.contains("mdc1Info")) {
                back["mdc1EndpointMf"] = dc.at("mdc1Info").at("localMdc1Endpoint");
            }
            if (dc.contains("mdc2Info")) {
                back["mdc2EndpointInfo"]["mdc2EndpointMf"] =
                    dc.at("mdc2Info").at("localMdc2Endpoint");
            }
        } catch (const json::exception& e) {
            spdlog::warn("imsas: the answer of the MF cannot be used: {}", e.what());
            return tl::unexpected(Refusal{.status = 500,
                                          .cause = "SYSTEM_FAILURE",
                                          .detail = "the MF gives no usable media",
                                          .pointer = pointer.to_string()});
        }
    }
    return tl::expected<json, Refusal>(std::move(answer));
}

// --- the phones ---

void Sessions::advance(const JobRef& job) {
    Calls::Changes changes;
    Leg leg;
    std::string from;
    bool over = false;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = sessions_.find(job->session);
        over = it == sessions_.end();
        for (; !over && job->leg < it->second.legs.size(); ++job->leg) {
            for (const auto& [id, media] : job->adds) {
                if (const auto text = media.offers.find(job->leg); text != media.offers.end()) {
                    changes[id] = text->second;
                }
            }
            for (const auto& [id, media] : job->removes) {
                if (std::ranges::contains(media.legs, job->leg)) {
                    changes[id] = std::nullopt;
                }
            }
            if (!changes.empty()) {
                leg = it->second.legs[job->leg];
                from = it->second.legs[1 - job->leg].user;
                break;
            }
        }
    }
    if (over) {
        job->failure = "the session is over";
    }
    if (changes.empty()) {
        return finish(job);
    }
    const auto done = [this, job](const Calls::Outcome& what) {
        post([this, job, what] {
            try {
                outcome(job, what);
            } catch (const std::exception& e) { // what the phone or the MF says makes no sense
                spdlog::warn("imsas: session {}: {}", job->session, e.what());
                job->failure = "an answer cannot be used";
                finish(job);
            }
        });
    };
    if (leg.running) {
        return calls_.offer(leg.call, leg.served, changes, done);
    }
    const auto via = needs_.scscf(leg.user);
    if (!via) {
        job->failure = leg.user + " is not registered here";
        return finish(job);
    }
    calls_.start(leg.call, from, leg.user, *via, changes, done);
}

void Sessions::outcome(const JobRef& job, const Calls::Outcome& what) {
    if (what.code == 491 && ++job->tries < kMostTries) {
        const std::scoped_lock lock(mutex_);
        delayed_.emplace_back(needs_.now() + std::chrono::seconds(1),
                              [this, job] { advance(job); });
        return;
    }
    if (what.code >= 300 && !job->adds.empty()) { // what goes, goes
        job->failure = "the phone answers " + std::to_string(what.code);
        return finish(job);
    }
    job->changed.push_back(job->leg);
    {
        const std::scoped_lock lock(mutex_);
        if (const auto it = sessions_.find(job->session); it != sessions_.end()) {
            it->second.legs[job->leg].running = true;
        }
    }
    for (auto& [id, media] : job->adds) {
        if (std::ranges::contains(media.legs, job->leg) && !connect(media, job->leg, what, id)) {
            job->failure = "the phone does not take the data channel";
            return finish(job);
        }
    }
    ++job->leg;
    job->tries = 0;
    advance(job);
}

// AG.2.1.1 step 16: the MF hears where the phone is.
bool Sessions::connect(Media& media,
                       std::size_t leg,
                       const Calls::Outcome& what,
                       const std::string& id) {
    const auto text = what.media.find(id);
    const auto all = text == what.media.end() ? std::vector<DataMedia>{}
                                              : data_media(what.session + text->second);
    if (all.empty() || !all.front().understood) {
        return false; // refused, or it says nothing that can be used
    }
    const auto& its = all.front();
    json dc{{"sctpPort", its.sctp_port.value_or(5000)}, {"fingerprints", its.fingerprints}};
    if (!its.tls_id.empty()) {
        dc["tlsId"] = its.tls_id;
    }
    if (!its.setup.empty()) {
        dc["securitySetup"] = upper(its.setup);
    }
    json at{{"ip", {{"ipv4Addr", address_in(text->second, what.session)}}},
            {"transport", "UDP"},
            {"portNumber", std::stoi(port_of(text->second))}};
    const auto index = std::ranges::find(media.legs, leg) - media.legs.begin();
    const auto path = "/terminations/" + std::to_string(index) + "/medias/0";
    const auto taken = needs_.mf(
        "PATCH",
        media.context,
        json::array(
            {{{"op", "add"}, {"path", path + "/remoteMbEndpoint"}, {"value", std::move(at)}},
             {{"op", "add"},
              {"path", path + "/dcMedia/remoteDcEndpoint"},
              {"value", std::move(dc)}}}));
    return taken && taken->status == 200;
}

void Sessions::drop(const Media& media) {
    if (!media.context.empty()) {
        needs_.mf("DELETE", media.context, {});
    }
}

void Sessions::tell(const std::string& event,
                    const Session& session,
                    const json& media,
                    const std::string& id,
                    const std::string& failure) {
    // NOTE 2 of AG.2.1.1: the DCSF hears of it too. Its answer changes nothing.
    json note{{"notificationEvent", {{"eventType", event}, {"eventInitiator", "EXTERNAL_PARTY"}}},
              {"sessionId", id},
              {"sessionInfo",
               {{"callingIdentity", session.calling}, {"calledIdentity", session.called}}}};
    needs_.ask(session.user, note);
    if (session.uri.empty()) {
        return;
    }
    json out{{"sessionId", id},
             {"eventType", event},
             {"notifCorrelationId", session.correlation},
             {"callingIdentity", session.calling},
             {"calledIdentity", session.called}};
    if (!media.empty()) {
        out["mediaInfoSet"] = media;
    }
    if (!failure.empty()) {
        out["failureReason"] = failure;
    }
    needs_.tell(session.uri, out);
}

void Sessions::finish(const JobRef& job) {
    if (job->quiet) {
        return;
    }
    const bool good = job->failure.empty();
    Session session;
    bool over = false;
    auto media = json::array();
    {
        const std::scoped_lock lock(mutex_);
        const auto it = sessions_.find(job->session);
        over = it == sessions_.end();
        if (!over) {
            auto& now = it->second;
            now.busy = false;
            if (good) {
                now.media.insert(job->adds.begin(), job->adds.end());
                for (const auto& [id, one] : job->removes) {
                    now.media.erase(id);
                }
            }
            std::erase_if(now.order,
                          [&](const std::string& id) { return !now.media.contains(id); });
            for (const auto& id : now.order) {
                media.push_back(shown_media(now.media.at(id), now, true));
            }
            session = now;
            if (!good && job->create) {
                sessions_.erase(it);
            }
        }
    }
    for (const auto& [id, one] : good && !over ? job->removes : job->adds) {
        drop(one);
    }
    if (over) {
        return;
    }
    if (!good) {
        spdlog::info("imsas: session {}: {}", job->session, job->failure);
        if (job->create) {
            for (const auto& leg : session.legs) {
                calls_.stop(leg.call);
            }
        } else if (!job->changed.empty() && !job->adds.empty()) {
            // One phone took it and the other did not: it goes there too.
            const auto back = std::make_shared<Job>();
            back->session = job->session;
            back->quiet = true;
            back->removes = job->adds;
            for (auto& [id, one] : back->removes) {
                std::erase_if(one.legs, [&](std::size_t leg) {
                    return !std::ranges::contains(job->changed, leg);
                });
            }
            post([this, back] { advance(back); });
        }
    }
    const std::string what = job->create ? "SESSION_ESTABLISHMENT_" : "MEDIA_CHANGE_";
    tell(what + (good ? "SUCCESS" : "FAILURE"),
         session,
         media,
         job->session,
         good ? std::string() : job->failure);
}

// --- what ends ---

void Sessions::ended(const Calls::Ended& what) {
    const bool second = what.session.ends_with("-b"); // the other phone of a session from here
    const auto id = second ? what.session.substr(0, what.session.size() - 2) : what.session;
    Session session;
    std::vector<Media> gone;
    auto media = json::array();
    {
        const std::scoped_lock lock(mutex_);
        const auto it = sessions_.find(id);
        if (it == sessions_.end()) {
            return;
        }
        auto& now = it->second;
        if (what.media.empty()) {
            for (const auto& [name, one] : now.media) {
                gone.push_back(one);
            }
            session = std::move(now);
            sessions_.erase(it);
        } else {
            const auto one = now.media.find(what.media);
            if (one == now.media.end()) {
                return;
            }
            gone.push_back(one->second);
            now.media.erase(one);
            std::erase(now.order, what.media);
            for (const auto& name : now.order) {
                if (now.media.contains(name)) {
                    media.push_back(shown_media(now.media.at(name), now, true));
                }
            }
            session = now;
        }
    }
    post([this, what, id, session, gone, media] {
        for (const auto& one : gone) {
            drop(one);
        }
        if (what.media.empty()) {
            if (session.own) {
                for (const auto& leg : session.legs) {
                    calls_.stop(leg.call);
                }
            }
            return tell("SESSION_TERMINATION", session, {}, id, {});
        }
        // The other phone of this application has nobody to talk to any more.
        const auto back = std::make_shared<Job>();
        back->session = id;
        back->quiet = true;
        const std::size_t closed_by =
            session.own ? (what.session == id ? 0 : 1) : (what.by_served ? 0 : 1);
        auto rest = gone.front();
        std::erase(rest.legs, closed_by);
        if (!rest.legs.empty()) {
            back->removes.emplace(what.media, std::move(rest));
            advance(back);
        }
        tell("MEDIA_CHANGE_SUCCESS", session, media, id, {});
    });
}

} // namespace imsas
