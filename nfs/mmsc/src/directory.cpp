#include "directory.hpp"

#include "sbi_core/uri.hpp"

#include <utility>

#include "TS26510_CommonData_grp.hpp" // IdTranslationResult (TS29503_Nudm_SDM.yaml)

namespace mmsc {
namespace {

using nlohmann::json;
namespace http2 = sbi_core::http2;

bool has_number(const std::string& gpsi) {
    return gpsi.starts_with("msisdn-");
}

} // namespace

SbiDirectory::SbiDirectory(Config config, http2::TlsConfig tls)
    : config_(std::move(config)), client_(std::move(tls)) {
    client_.set_timeouts(config_.timeout, config_.timeout);
}

Directory::Answer SbiDirectory::by_address(const std::string& ipv4) {
    http2::ClientRequest req;
    req.method = "GET";
    req.url = config_.bsf_base_url +
              "/nbsf-management/v1/pcfBindings?ipv4Addr=" + sbi_core::uri::encode_query_value(ipv4);
    if (!config_.dnn.empty()) {
        req.url += "&dnn=" + sbi_core::uri::encode_query_value(config_.dnn);
    }
    const auto resp = client_.send(req);
    if (!resp) {
        return tl::unexpected("the BSF did not answer: " + resp.error());
    }
    if (resp->status == 204 || resp->status == 404) {
        return std::nullopt;
    }
    const auto binding = json::parse(resp->body, nullptr, false);
    if (resp->status != 200 || !binding.is_object()) {
        return tl::unexpected("the BSF answered " + std::to_string(resp->status));
    }
    const auto text = [&](const char* name) {
        return binding.contains(name) && binding.at(name).is_string()
                   ? binding.at(name).get<std::string>()
                   : std::string();
    };
    Subscriber who{text("supi"), text("gpsi")};
    if (who.supi.empty()) {
        return std::nullopt;
    }
    if (has_number(who.gpsi)) {
        return who;
    }
    return by_number(who.supi); // the binding has no number: the UDM may know one
}

Directory::Answer SbiDirectory::by_number(const std::string& id) {
    http2::ClientRequest req;
    req.method = "GET";
    req.url = config_.udm_base_url + "/nudm-sdm/v2/" + sbi_core::uri::encode_query_value(id) +
              "/id-translation-result?requested-gpsi-type=MSISDN";
    const auto resp = client_.send(req);
    if (!resp) {
        return tl::unexpected("the UDM did not answer: " + resp.error());
    }
    if (resp->status == 404) {
        return std::nullopt;
    }
    if (resp->status != 200) {
        return tl::unexpected("the UDM answered " + std::to_string(resp->status));
    }
    try {
        const auto found = json::parse(resp->body).get<sbi_gen::IdTranslationResult>();
        const auto gpsi = has_number(id) ? id : found.gpsi.value_or("");
        if (!has_number(gpsi)) {
            return std::nullopt;
        }
        return Subscriber{found.supi, gpsi};
    } catch (const json::exception& e) {
        return tl::unexpected(std::string("IdTranslationResult: ") + e.what());
    }
}

} // namespace mmsc
