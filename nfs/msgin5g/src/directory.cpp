#include "directory.hpp"

#include "TS29538_MSGG_L3GDelivery_grp.hpp"

namespace msgin5g {

using nlohmann::json;
using Type = sbi_gen::AddressType;

bool Caller::is(const std::string& name) const {
    return !name.empty() && name != "localhost" &&
           (token_sub == name || certificate.contains(name));
}

std::string domain_of(const std::string& service_id) {
    const auto at = service_id.rfind('@');
    return at == std::string::npos ? std::string{} : service_id.substr(at + 1);
}

const Network* Directory::network_of(const std::string& service_id) const {
    const auto it = networks.find(domain_of(service_id));
    return it == networks.end() ? nullptr : &it->second;
}

bool Directory::speaks_for(const Caller& caller, const json& address) const {
    const auto& id = address.at("addr").get_ref<const std::string&>();
    const auto& type = address.at("addrType").get_ref<const std::string&>();
    if (type == Type::AS) {
        if (const auto it = applications.find(id); it != applications.end()) {
            return caller.is(it->second.caller);
        }
    }
    if (type == Type::BC) {
        return caller.is(broadcast_caller);
    }
    const auto* network = network_of(id);
    return network != nullptr && caller.is(network->caller) &&
           (type == Type::UE || (type == Type::AS && network->kind == Network::Kind::Server));
}

tl::expected<Directory, std::string> parse_directory(const json& config) {
    const std::set<std::string> types{Type::UE, Type::AS, Type::GROUP, Type::BC, Type::TOPIC};
    const auto https = [](const std::string& url) {
        return url.starts_with("https://") && url.size() > 8 && !url.ends_with("/");
    };
    Directory out;
    try {
        for (const auto& one : config.at("applications")) {
            const auto id = one.at("as_svc_id").get<std::string>();
            Application app{.caller = one.at("caller").get<std::string>(),
                            .may_send_to = one.at("may_send_to").get<std::set<std::string>>()};
            if (id.empty() || app.caller.empty()) {
                return tl::unexpected("applications: as_svc_id and caller must not be empty");
            }
            for (const auto& type : app.may_send_to) {
                if (!types.contains(type)) {
                    return tl::unexpected("applications: may_send_to has \"" + type + "\"");
                }
            }
            if (!out.applications.emplace(id, std::move(app)).second) {
                return tl::unexpected("applications: " + id + " is there twice");
            }
        }
        for (const auto& one : config.at("networks")) {
            const auto domain = one.at("domain").get<std::string>();
            const auto kind = one.at("kind").get<std::string>();
            Network network{.kind = kind == "L3G"   ? Network::Kind::Legacy3gpp
                                    : kind == "N3G" ? Network::Kind::Non3gpp
                                                    : Network::Kind::Server,
                            .base_url = one.at("base_url").get<std::string>(),
                            .caller = one.at("caller").get<std::string>()};
            if (domain.empty() || domain.contains('@') || network.caller.empty() ||
                !https(network.base_url) || (kind != "L3G" && kind != "N3G" && kind != "SERVER")) {
                return tl::unexpected("networks: each needs a domain, a kind (L3G, N3G, SERVER), "
                                      "an https base_url without / at its end, and a caller");
            }
            if (!out.networks.emplace(domain, std::move(network)).second) {
                return tl::unexpected("networks: " + domain + " is there twice");
            }
        }
        const auto& broadcast = config.at("broadcast_gateway");
        out.broadcast_base_url = broadcast.at("base_url").get<std::string>();
        out.broadcast_caller = broadcast.at("caller").get<std::string>();
        if (!out.broadcast_base_url.empty() && !https(out.broadcast_base_url)) {
            return tl::unexpected("broadcast_gateway: base_url is empty or https");
        }
    } catch (const json::exception& e) {
        return tl::unexpected(std::string(e.what()));
    }
    return out;
}

} // namespace msgin5g
