#include "charging.hpp"

#include "sbi_core/datetime.hpp"

namespace mmsc {
namespace {

using nlohmann::json;

json information(const Message& message) {
    const auto& mm = message.submission;
    json info{{"submissionTime", sbi_core::format_rfc3339(message.submitted_at)},
              {"messageID", message.id},
              {"messageSize", mm.content().size()},
              {"mmContentType",
               {{"addtypeInfo", mm.content_type()}, {"contentSize", mm.content().size()}}},
              // Table 1 of MMS_ENC: allowed unless the originator says no.
              {"adaptations", mm.octet(FieldName::kAdaptationAllowed) != kNo}};
    if (const auto priority = mm.octet(FieldName::kPriority);
        priority && *priority >= 128 && *priority <= 130) {
        static constexpr const char* kPriorities[] = {"LOW", "NORMAL", "HIGH"};
        info["mmPriority"] = kPriorities[*priority - 128];
    }
    if (const auto value = mm.octet(FieldName::kMessageClass)) {
        if (const auto name = message_class_name(*value); !name.empty()) {
            info["messageClass"] = name;
        }
    } else if (const auto token = mm.text(FieldName::kMessageClass)) {
        info["messageClass"] = *token;
    }
    if (const auto value = mm.octet(FieldName::kContentClass)) {
        if (const auto name = content_class_name(*value); !name.empty()) {
            info["contentClass"] = name;
        }
    }
    const auto flag = [&](FieldName field, const char* name) {
        if (const auto value = mm.octet(field)) {
            info[name] = *value == kYes;
        }
    };
    flag(FieldName::kDeliveryReport, "deliveryReportRequested");
    flag(FieldName::kReadReport, "readReplyReportRequested");
    flag(FieldName::kDrmContent, "dRMContent");
    const auto word = [&](FieldName field, const char* name) {
        if (auto value = mm.text(field)) {
            info[name] = std::move(*value);
        }
    };
    word(FieldName::kApplicId, "applicID");
    word(FieldName::kReplyApplicId, "replyApplicID");
    word(FieldName::kAuxApplicInfo, "auxApplicInfo");
    return info;
}

// TS 32.270 table 6.4.2.1: a SUPI "is present if different from subscriber identifier field".
json party(const char* role, const Subscriber& who, bool charged) {
    json out{{std::string(role) + "GPSI", who.gpsi}};
    if (!charged) {
        out[std::string(role) + "SUPI"] = who.supi;
    }
    return out;
}

} // namespace

json submission_charging(const Message& message, std::int64_t rating_group) {
    auto info = information(message);
    info["messageType"] = "submission";
    info["mmOriginatorInfo"] = party("originator", message.originator, true);
    auto& recipients = info["mmRecipientInfoList"] = json::array();
    for (const auto& recipient : message.recipients) {
        recipients.push_back(
            party("recipient", recipient, recipient.supi == message.originator.supi));
    }
    const json used{{"localSequenceNumber", 1},
                    {"serviceSpecificUnits", message.recipients.size()}};
    return json{{"mMSChargingInformation", std::move(info)},
                {"multipleUnitUsage",
                 json::array({json{{"ratingGroup", rating_group},
                                   {"usedUnitContainer", json::array({used})}}})}};
}

json retrieval_charging(const Message& message,
                        const Subscriber& recipient,
                        std::int64_t rating_group,
                        Delivery delivery) {
    auto info = information(message);
    info["messageType"] = "delivery";
    info["mmOriginatorInfo"] =
        party("originator", message.originator, recipient.supi == message.originator.supi);
    info["mmRecipientInfoList"] = json::array({party("recipient", recipient, true)});
    json usage{{"ratingGroup", rating_group}};
    if (delivery == Delivery::Asked) {
        usage["requestedUnit"] = {{"serviceSpecificUnits", 1}};
    } else {
        usage["usedUnitContainer"] =
            json::array({json{{"localSequenceNumber", 1},
                              {"serviceSpecificUnits", delivery == Delivery::Done ? 1 : 0}}});
    }
    return json{{"mMSChargingInformation", std::move(info)},
                {"multipleUnitUsage", json::array({std::move(usage)})}};
}

} // namespace mmsc
