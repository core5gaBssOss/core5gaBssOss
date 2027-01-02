#include "external.hpp"

namespace dcsf {

using nlohmann::json;

std::set<std::string> targets_of(const json& event) {
    std::set<std::string> out;
    for (const auto& media : event.at("mediaInfoSet")) {
        for (const auto& para : media.value("dcMediaParas", json::array())) {
            for (const auto& target : para.value("targetIds", json::array())) {
                for (const char* name : {"callingIdentity", "calledIdentity"}) {
                    if (target.contains(name)) {
                        out.insert(target.at(name).get<std::string>());
                    }
                }
            }
        }
    }
    return out;
}

bool allows(const Rights& rights, const json& event) {
    for (const auto& media : event.at("mediaInfoSet")) {
        for (const auto& para : media.value("dcMediaParas", json::array())) {
            const auto application =
                para.value("appBindingInfo", json::object()).value("applicationId", std::string());
            if (para.at("dcType") == "BDC"
                    ? !rights.bootstrap
                    : !rights.all_applications && !rights.applications.contains(application)) {
                return false;
            }
        }
    }
    return true;
}

std::optional<json>
instructions(const json& event,
             const std::function<std::optional<ApplicationList>(const std::string& user)>& list) {
    auto out = json::object();
    for (const auto& media : event.at("mediaInfoSet")) {
        if (media.at("mediaType") != "DC" || !media.contains("dcMediaParas")) {
            return std::nullopt;
        }
        const auto& para = media.at("dcMediaParas").at(0);
        json spec{{"streams", json::object()}};
        if (para.at("dcType") == "BDC") {
            // One list for all its phones: each has its own, so it is for one.
            const auto users = targets_of({{"mediaInfoSet", json::array({media})}});
            const auto its = users.size() == 1 ? list(*users.begin()) : std::nullopt;
            if (!its) {
                return std::nullopt;
            }
            spec["mediaProxyConfig"] = "HTTP_PROXY";
            spec["mdc1EndpointDcsf"] = its->endpoint;
            spec["streams"]["0"] = {{"streamId", 0}};
            spec["replaceHttpUrls"]["0"] = {{"streamId", 0}, {"replaceHttpUrl", its->root}};
        } else {
            const auto& application = para.at("appBindingInfo");
            for (const auto& one : application.value("appDcInfoList", json::array())) {
                spec["streams"][std::to_string(one.at("streamId").get<int>())] = {
                    {"streamId", one.at("streamId")}};
            }
            if (spec["streams"].empty()) { // the consumer left it open
                spec["streams"]["1000"] = {{"streamId", 1000}};
            }
            spec["appBindingInfo"] = application;
            spec["mediaProxyConfig"] = "DC_APPLICATION_PROXY";
            if (para.contains("mdc2EndpointInfo")) {
                const auto& server = para.at("mdc2EndpointInfo");
                spec["mdc2EndpointInfo"] = server;
                const auto protocol = server.value("mdc2Protocol", "UDP/DTLS/SCTP");
                spec["mediaProxyConfig"] = protocol.starts_with("TCP") ? "HTTP_PROXY"
                                           : protocol == "UDP"         ? "UDP_PROXY"
                                                                       : "DC_APPLICATION_PROXY";
            }
        }
        out[media.at("mediaCorrectionId").get<std::string>()] = {
            {"mediaId", nullptr},
            {"mediaResourceType", "DC"},
            {"mediaInstruction", "ORIGINATE_MEDIA"},
            {"dcMediaSpecification", spec}};
    }
    return out.empty() ? std::nullopt : std::optional(out);
}

} // namespace dcsf
