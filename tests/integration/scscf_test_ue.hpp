#pragma once

// What the UE and its P-CSCF do towards an S-CSCF: REGISTER requests as the P-CSCF forwards them
// (TS 24.229 5.2.2) and the UE's answer to an IMS AKA challenge (5.1.1.5).

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <resip/stack/ExtensionParameter.hxx>
#include <resip/stack/Helper.hxx>
#include <resip/stack/SipMessage.hxx>
#include <string>
#include <vector>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/milenage.hpp"
#include "ims_sip/charging_vector.hpp"
#include "ims_sip/digest_aka.hpp"

namespace scscf_test {

inline const std::string kDomain = "ims.mnc070.mcc999.3gppnetwork.org";
inline const std::string kImpi = "999700000000101@" + kDomain;
inline const std::string kImpu = "sip:" + kImpi;

struct Ue {
    std::string impi = kImpi;
    std::string impu = kImpu;
    std::string contact = "sip:ue@192.0.2.10:5090";
    std::string call_id = "call-1";
    std::string hop = "sip:pcscf@127.0.0.1:25480;lr"; // Path
    std::uint32_t expires = 3600;
    std::uint32_t cseq = 0;

    std::unique_ptr<resip::SipMessage> request(const std::string& integrity) {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(resip::REGISTER);
        m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data("sip:" + kDomain));
        m->header(resip::h_To) = resip::NameAddr(resip::Data("<" + impu + ">"));
        m->header(resip::h_From) = m->header(resip::h_To);
        m->header(resip::h_From).param(resip::p_tag) = resip::Helper::computeTag(8);
        m->header(resip::h_CallId).value() = resip::Data(call_id);
        m->header(resip::h_CSeq).method() = resip::REGISTER;
        m->header(resip::h_CSeq).sequence() = ++cseq;
        m->header(resip::h_MaxForwards).value() = 69;
        m->header(resip::h_Vias).push_back(resip::Via());
        m->header(resip::h_Contacts)
            .push_back(contact == "*" ? all() : resip::NameAddr(resip::Data("<" + contact + ">")));
        m->header(resip::h_Expires).value() = expires;
        m->header(resip::h_Paths).push_back(resip::NameAddr(resip::Data("<" + hop + ">")));
        m->header(resip::h_PVisitedNetworkIDs)
            .push_back(resip::TokenOrQuotedStringCategory(resip::Data(kDomain), false));
        m->header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector("icid-" + std::to_string(cseq), "", "visited.test");
        resip::Auth auth;
        auth.scheme() = "Digest";
        auth.param(resip::p_username) = resip::Data(impi);
        auth.param(resip::p_realm) = resip::Data(kDomain);
        auth.param(resip::p_uri) = resip::Data("sip:" + kDomain);
        auth.param(resip::p_nonce) = "";
        auth.param(resip::p_response) = "";
        if (!integrity.empty()) {
            auth.param(resip::ExtensionParameter("integrity-protected")) = resip::Data(integrity);
        }
        m->header(resip::h_Authorizations).push_back(auth);
        return m;
    }

    // The protected REGISTER answering `challenge`, computed from the USIM's RES, IK and CK.
    std::unique_ptr<resip::SipMessage> answer(const resip::SipMessage& challenge,
                                              const std::vector<std::uint8_t>& res,
                                              const ims_sip::Key128& ik,
                                              const ims_sip::Key128& ck) {
        auto m = request("yes");
        const auto& www = challenge.header(resip::h_WWWAuthenticates).front();
        auto& auth = m->header(resip::h_Authorizations).front();
        auth.param(resip::p_realm) = www.param(resip::p_realm);
        auth.param(resip::p_nonce) = www.param(resip::p_nonce);
        auth.param(resip::p_algorithm) = www.param(resip::p_algorithm);
        auth.param(resip::p_qop) = "auth";
        auth.param(resip::p_nc) = "00000001";
        auth.param(resip::p_cnonce) = "0a4f113b";
        const std::string realm = www.param(resip::p_realm).c_str();
        const std::string nonce = www.param(resip::p_nonce).c_str();
        auth.param(resip::p_response) = resip::Data(*ims_sip::aka_digest_response(
            *ims_sip::parse_aka_algorithm(www.param(resip::p_algorithm).c_str()),
            res,
            ik,
            ck,
            {.username = impi,
             .realm = realm,
             .uri = "sip:" + kDomain,
             .nonce = nonce,
             .method = "REGISTER",
             .qop = "auth",
             .nonce_count = "00000001",
             .cnonce = "0a4f113b"}));
        return m;
    }

    // The UE's or its P-CSCF's subscription to the registration state (5.1.1.3, 5.2.3). `asserted`
    // is what P-Asserted-Identity says, `route` the Service-Route if the UE sends it.
    std::unique_ptr<resip::SipMessage> subscribe(const std::string& asserted,
                                                 const std::string& subscriber,
                                                 const std::string& route = "") {
        auto m = std::make_unique<resip::SipMessage>();
        m->header(resip::h_RequestLine) = resip::RequestLine(resip::SUBSCRIBE);
        m->header(resip::h_RequestLine).uri() = resip::Uri(resip::Data(impu));
        m->header(resip::h_To) = resip::NameAddr(resip::Data("<" + impu + ">"));
        m->header(resip::h_From) = resip::NameAddr(resip::Data("<" + asserted + ">"));
        m->header(resip::h_From).param(resip::p_tag) = "sub-tag";
        m->header(resip::h_CallId).value() = resip::Data("sub-" + call_id);
        m->header(resip::h_CSeq).method() = resip::SUBSCRIBE;
        m->header(resip::h_CSeq).sequence() = ++cseq;
        m->header(resip::h_MaxForwards).value() = 69;
        m->header(resip::h_Vias).push_back(resip::Via());
        m->header(resip::h_Contacts)
            .push_back(resip::NameAddr(resip::Data("<" + subscriber + ">")));
        m->header(resip::h_Expires).value() = 7200;
        m->header(resip::h_Event).value() = "reg";
        m->header(resip::h_PAssertedIdentities)
            .push_back(resip::NameAddr(resip::Data("<" + asserted + ">")));
        m->header(resip::h_PChargingVector) =
            *ims_sip::make_charging_vector("icid-sub", "", "visited.test");
        if (!route.empty()) {
            m->header(resip::h_Routes).push_back(resip::NameAddr(resip::Data(route)));
        }
        return m;
    }

    static resip::NameAddr all() {
        resip::NameAddr contact;
        contact.setAllContacts();
        return contact;
    }
};

inline int code(const resip::SipMessage& response) {
    return response.header(resip::h_StatusLine).statusCode();
}

} // namespace scscf_test
