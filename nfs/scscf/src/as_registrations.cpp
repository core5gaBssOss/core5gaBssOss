#include "as_registrations.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <resip/stack/ExtensionHeader.hxx>
#include <resip/stack/Helper.hxx>
#include <rutil/BaseException.hxx>

#include "ims_sip/charging_vector.hpp"

namespace scscf {
namespace {

using Type = sbi_gen::RegistrationType;

std::string text(const resip::Data& data) {
    return {data.data(), data.size()};
}

const std::string* first_usable(const ServiceProfile& service, const Profile& profile) {
    for (const auto& uri : service.identities) {
        const auto it = std::ranges::find(profile.identities, uri, &PublicIdentity::uri);
        if (it != profile.identities.end() && !it->barred) {
            return &uri;
        }
    }
    return nullptr;
}

} // namespace

void AsRegistrations::changed(const Change& change) {
    for (const auto& [binding, end] : change.ended) {
        // The same identities, now from another address or with a new profile: not gone.
        if (!change.bound || change.bound->profile.identities.front().uri !=
                                 binding.profile.identities.front().uri) {
            tell(change, binding, Type::DE_REGISTRATION);
        }
    }
    if (change.bound) {
        tell(change,
             *change.bound,
             change.bound->refreshed ? Type::RE_REGISTRATION : Type::INITIAL_REGISTRATION);
    }
}

void AsRegistrations::tell(const Change& change, const Binding& binding, const std::string& type) {
    const bool leaves = type == Type::DE_REGISTRATION;
    const resip::NameAddr self{resip::Uri(resip::Data(config_.server_name))};
    // Application servers send the requests they start to the Contact (5.7.3).
    const resip::NameAddr reachable{resip::Uri(resip::Data(config_.route_uri))};
    for (const auto& service : binding.profile.services) {
        const auto* identity = first_usable(service, binding.profile);
        if (identity == nullptr) {
            continue;
        }
        const resip::NameAddr user{resip::Uri(resip::Data(*identity))};
        for (const auto& ifc :
             ordered_ifcs(service.ifcs, service.shared_ifc_sets, config_.shared_ifc_sets)) {
            try {
                // 5.4.1.7 a) to f)
                std::unique_ptr<resip::SipMessage> m(
                    resip::Helper::makeRegister(user, self, reachable));
                if (!matches(
                        ifc.trigger, change.request != nullptr ? *change.request : *m, "", type)) {
                    continue;
                }
                m->header(resip::h_RequestLine).uri() =
                    resip::Uri(resip::Data(ifc.appServer.asUri));
                const auto left = std::chrono::ceil<std::chrono::seconds>(binding.expires_at -
                                                                          Registrar::Clock::now());
                m->header(resip::h_Expires).value() =
                    leaves ? 0U
                           : static_cast<std::uint32_t>(std::max<std::int64_t>(left.count(), 1));
                if (!leaves) { // h)
                    if (auto vector =
                            ims_sip::make_charging_vector(binding.icid, "", config_.home_network)) {
                        m->header(resip::h_PChargingVector) = *vector;
                    }
                }
                if (change.request != nullptr) {
                    if (change.request->exists(resip::h_PAccessNetworkInfos)) {
                        m->header(resip::h_PAccessNetworkInfos) =
                            change.request->header(resip::h_PAccessNetworkInfos);
                    }
                    if (change.request->exists(resip::h_PVisitedNetworkIDs)) {
                        m->header(resip::h_PVisitedNetworkIDs) =
                            change.request->header(resip::h_PVisitedNetworkIDs);
                    }
                }
                {
                    const std::scoped_lock lock(mutex_);
                    if (pending_.size() >= config_.max_pending) {
                        spdlog::warn("scscf: too many application servers do not answer, {} is "
                                     "not told of a registration",
                                     ifc.appServer.asUri);
                        continue;
                    }
                    pending_.emplace(
                        text(m->getTransactionId()),
                        Pending{.impi = change.impi,
                                .as_uri = ifc.appServer.asUri,
                                .ends_registration =
                                    !leaves && !ifc.appServer.sessionContinue.value_or(true)});
                }
                send_(std::move(m));
            } catch (const resip::BaseException& error) {
                spdlog::warn("scscf: no REGISTER to application server {}: {}",
                             ifc.appServer.asUri,
                             error.getMessage().c_str());
            }
        }
    }
}

bool AsRegistrations::response(const resip::SipMessage& response) {
    if (response.method() != resip::REGISTER) {
        return false;
    }
    const int code = response.header(resip::h_StatusLine).statusCode();
    Pending pending;
    {
        const std::scoped_lock lock(mutex_);
        const auto it = pending_.find(text(response.getTransactionId()));
        if (it == pending_.end()) {
            return false;
        }
        if (code < 200) {
            return true;
        }
        pending = std::move(it->second);
        pending_.erase(it);
    }
    if (code >= 300) {
        spdlog::warn("scscf: application server {} answers a third-party REGISTER with {}",
                     pending.as_uri,
                     code);
    }
    if ((code == 408 || code / 100 == 5) && pending.ends_registration) {
        deregister_(pending.impi);
    }
    return true;
}

} // namespace scscf
