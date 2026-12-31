#include "charging_information.hpp"

#include <iterator>

#include "TS26510_CommonData_grp.hpp"

namespace chf {

DetectedChargingInformation
detect_charging_information(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    DetectedChargingInformation out;

    // One line per charging-information block TS 32.291 defines. Ordered as the specification
    // lists them, and exhaustive: every optional block on the generated request DTO appears here.
    //
    // The macro keeps that exhaustiveness checkable by eye -- twenty-five near-identical branches
    // written out by hand is where a type gets quietly omitted and a service stops being billable.
#define CHF_DETECT(field, name)                                                                    \
    if (request.field.has_value()) {                                                               \
        if (out.type.empty()) {                                                                    \
            out.type = (name);                                                                     \
        }                                                                                          \
        out.payload[(name)] = nlohmann::json(*request.field);                                      \
    }

    CHF_DETECT(pDUSessionChargingInformation, "PDUSession")
    CHF_DETECT(sMSChargingInformation, "SMS")
    CHF_DETECT(mMTelChargingInformation, "MMTel")
    CHF_DETECT(iMSChargingInformation, "IMS")
    CHF_DETECT(mMSChargingInformation, "MMS")
    CHF_DETECT(registrationChargingInformation, "Registration")
    CHF_DETECT(n2ConnectionChargingInformation, "N2Connection")
    CHF_DETECT(locationReportingChargingInformation, "LocationReporting")
    CHF_DETECT(nEFChargingInformation, "NEF")
    CHF_DETECT(mBSSessionChargingInformation, "MBSSession")
    CHF_DETECT(proSeChargingInformation, "ProSe")
    CHF_DETECT(lCSInformation, "LCS")
    CHF_DETECT(roamingQBCInformation, "RoamingQBC")
    CHF_DETECT(nSPAChargingInformation, "NSPA")
    CHF_DETECT(networkSharingChargingInformation, "NetworkSharing")
    CHF_DETECT(nSMChargingInformation, "NSM")
    CHF_DETECT(nSACFChargingInformation, "NSACF")
    CHF_DETECT(nSSAAChargingInformation, "NSSAA")
    CHF_DETECT(tSNChargingInformation, "TSN")
    CHF_DETECT(rangingSLChargingInformation, "RangingSL")
    CHF_DETECT(edgeInfrastructureUsageChargingInformation, "EdgeInfrastructureUsage")
    CHF_DETECT(eASDeploymentChargingInformation, "EASDeployment")
    CHF_DETECT(directEdgeEnablingServiceChargingInformation, "DirectEdgeEnablingService")
    CHF_DETECT(exposedEdgeEnablingServiceChargingInformation, "ExposedEdgeEnablingService")
    CHF_DETECT(interCHFInformation, "InterCHF")

#undef CHF_DETECT

    return out;
}

void flatten_attributes(const nlohmann::json& value,
                        const std::string& prefix,
                        nlohmann::json& out,
                        int max_depth) {
    if (max_depth <= 0) {
        return;
    }
    if (value.is_object()) {
        for (const auto& [key, child] : value.items()) {
            flatten_attributes(
                child, prefix.empty() ? key : prefix + "." + key, out, max_depth - 1);
        }
        return;
    }
    if (value.is_array()) {
        // Indexed, not collapsed: a tariff priced on the first recipient of a multi-recipient MMS
        // is a real product, and collapsing the array would make it unexpressible.
        for (std::size_t i = 0; i < value.size(); ++i) {
            flatten_attributes(value[i], prefix + "." + std::to_string(i), out, max_depth - 1);
        }
        return;
    }
    if (value.is_null()) {
        // An absent value is not an attribute. Recording it as null would let a scope "match"
        // something the request never carried.
        return;
    }
    if (!prefix.empty()) {
        out[prefix] = value;
    }
}

nlohmann::json
collect_charging_attributes(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                            const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage) {
    nlohmann::json attributes = nlohmann::json::object();
    attributes["ratingGroup"] = usage.ratingGroup;
    if (usage.uPFID.has_value()) {
        attributes["uPFID"] = *usage.uPFID;
    }
    if (request.subscriberIdentifier.has_value()) {
        attributes["subscriberIdentifier"] = *request.subscriberIdentifier;
    }
    if (request.tenantIdentifier.has_value()) {
        attributes["tenantIdentifier"] = *request.tenantIdentifier;
    }
    // ADR-0344: the SERVICE this request charges for, as a scopable attribute. Without it an
    // operator cannot price an SMS differently from a PDU session, because nothing in the request
    // told the rating engine which one it was looking at.
    if (const auto detected = detect_charging_information(request); detected.present()) {
        attributes["chargingInformationType"] = detected.type;
        // ADR-0344: carried to the CDR writer through the attribute map rather than a new
        // parameter on every call site. Reserved key (leading underscore) so it cannot collide
        // with a flattened field name and cannot be scoped on by accident.
        attributes["_chargingInformationPayload"] = detected.payload;
        // ADR-0345: every scalar in every block present, as "<Type>.<dotted.path>". This is what
        // lets an operator price on any field the specification defines -- an SMS message type, an
        // MMTel supplementary service, an MBS session id -- without an engineering change here.
        // Added ALONGSIDE the hand-picked attributes above, never replacing them: those are the
        // short, stable names existing catalog entries already scope on, and renaming them would
        // silently break every configured product.
        flatten_attributes(detected.payload, std::string{}, attributes);
    }
    // ADR-1042: and the rest of the request, under the names of TS 32.291: what comes with every
    // service (nfConsumerIdentification, triggers, easid, ...) and what this usage says itself
    // (usedUnitContainer.0.pDUContainerInformation...). The blocks are already above.
    auto rest = nlohmann::json(request);
    for (auto it = rest.begin(); it != rest.end();) {
        const bool elsewhere = it.key() == "multipleUnitUsage" || it.key() == "lCSInformation" ||
                               it.key().ends_with("ChargingInformation") ||
                               it.key() == "roamingQBCInformation" ||
                               it.key() == "interCHFInformation";
        it = elsewhere ? rest.erase(it) : std::next(it);
    }
    flatten_attributes(rest, std::string{}, attributes);
    flatten_attributes(nlohmann::json(usage), std::string{}, attributes);
    if (request.pDUSessionChargingInformation.has_value() &&
        request.pDUSessionChargingInformation->userInformation.has_value() &&
        request.pDUSessionChargingInformation->userInformation->servedGPSI.has_value()) {
        attributes["servedGPSI"] =
            *request.pDUSessionChargingInformation->userInformation->servedGPSI;
    }
    if (request.pDUSessionChargingInformation.has_value() &&
        request.pDUSessionChargingInformation->pduSessionInformation.has_value()) {
        const auto& pdu = *request.pDUSessionChargingInformation->pduSessionInformation;
        attributes["dnnId"] = pdu.dnnId;
        attributes["pduSessionID"] = pdu.pduSessionID;
        if (pdu.networkSlicingInfo.has_value()) {
            // The S-NSSAI as the spec shapes it ({sst, sd}), so a catalog scope can constrain the
            // whole thing or -- via an array of them -- a set of slices.
            attributes["sNSSAI"] = nlohmann::json(pdu.networkSlicingInfo->sNSSAI);
        }
        if (pdu.ratType.has_value()) {
            attributes["ratType"] = nlohmann::json(*pdu.ratType);
        }
        if (pdu.chargingCharacteristics.has_value()) {
            attributes["chargingCharacteristics"] = *pdu.chargingCharacteristics;
        }
        // hPlmnId vs servingCNPlmnId is what makes a session roaming or not, so both are exposed:
        // C5's roaming rating is a scope over these two rather than a separate feature.
        if (pdu.hPlmnId.has_value()) {
            attributes["hPlmnId"] = nlohmann::json(*pdu.hPlmnId);
        }
        if (pdu.servingCNPlmnId.has_value()) {
            attributes["servingCNPlmnId"] = nlohmann::json(*pdu.servingCNPlmnId);
        }
        // ADR-0305 (C5 of ADR-0300): `roaming`, the one DERIVED attribute here -- every other key
        // is a field copied straight off the request.
        //
        // Why derive it rather than leave operators to scope on `servingCNPlmnId`: a roaming
        // tariff applies to EVERY visited network, so expressing it by exact PLMN would mean one
        // offering per partner and a catalog edit for every new roaming agreement. `roaming` makes
        // "charge roaming traffic differently" a single offering.
        //
        // It is derived, not invented: `servingCNPlmnId != hPlmnId` is the definition of roaming,
        // and both operands are real fields of the request this code already reads. When either is
        // absent the attribute is OMITTED rather than defaulted to false -- a request that does
        // not say where it is served cannot be asserted to be non-roaming, and a scope
        // constraining `roaming` then correctly fails to match rather than silently rating home
        // traffic as roaming or the reverse.
        if (pdu.hPlmnId.has_value() && pdu.servingCNPlmnId.has_value()) {
            attributes["roaming"] =
                nlohmann::json(*pdu.servingCNPlmnId) != nlohmann::json(*pdu.hPlmnId);
        }
    }
    return attributes;
}

} // namespace chf
