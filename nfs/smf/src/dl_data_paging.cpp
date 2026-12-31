#include "dl_data_paging.hpp"

#include "downlink_rule.hpp"
#include "pfcp_core/ie.hpp"
#include "pfcp_core/session_ies.hpp"

namespace smf::dl_paging {

namespace {

std::vector<std::uint8_t> update_dl_far(const std::vector<std::uint8_t>& apply_action) {
    std::vector<std::uint8_t> update_far;
    pfcp_core::encode_ie(update_far,
                         static_cast<std::uint16_t>(pfcp_core::IeType::FarId),
                         pfcp_core::encode_far_id(kDlFarId));
    pfcp_core::encode_ie(
        update_far, static_cast<std::uint16_t>(pfcp_core::IeType::ApplyAction), apply_action);
    std::vector<std::uint8_t> ies;
    pfcp_core::encode_ie(ies, static_cast<std::uint16_t>(pfcp_core::IeType::UpdateFar), update_far);
    return ies;
}

std::string problem_cause(const std::string& body) {
    try {
        const auto j = nlohmann::json::parse(body);
        // N1N2MessageTransferError wraps the ProblemDetails in "error"; the common 403 response
        // is a bare ProblemDetails.
        if (const auto it = j.find("error"); it != j.end() && it->is_object()) {
            return it->value("cause", std::string{});
        }
        return j.value("cause", std::string{});
    } catch (const nlohmann::json::exception&) {
        return {};
    }
}

} // namespace

std::vector<std::uint8_t> build_buffering_on_ies() {
    return update_dl_far(pfcp_core::encode_apply_action_buffer_notify_cp());
}

std::vector<std::uint8_t> build_discard_ies() {
    return update_dl_far(pfcp_core::encode_apply_action_drop());
}

std::optional<std::vector<std::uint16_t>>
downlink_data_report_pdr_ids(const std::vector<std::uint8_t>& session_report_ies) {
    const auto ies = pfcp_core::decode_ies(session_report_ies);
    if (!ies.has_value()) {
        return std::nullopt;
    }
    const auto* report_type =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::ReportType));
    if (report_type == nullptr ||
        !pfcp_core::decode_report_type_has_downlink_data_report(report_type->value)) {
        return std::nullopt;
    }
    const auto* report =
        pfcp_core::find_ie(*ies, static_cast<std::uint16_t>(pfcp_core::IeType::DownlinkDataReport));
    if (report == nullptr) {
        return std::nullopt;
    }
    return pfcp_core::decode_downlink_data_report_pdr_ids(report->value);
}

Decision decide(const nlohmann::json& sm_context) {
    if (sm_context.value(kUpCnxStateKey, std::string{}) != "DEACTIVATED") {
        return Decision::kUserPlaneNotIdle;
    }
    if (sm_context.value(kUeUnreachableKey, false)) {
        return Decision::kUeUnreachable;
    }
    if (sm_context.value(kPagingPendingKey, false)) {
        return Decision::kAlreadyPaging;
    }
    return Decision::kNotifyAmf;
}

AmfAnswer classify_amf_answer(int status, const std::string& body) {
    if (status == 200 || status == 202) {
        return AmfAnswer::kAccepted;
    }
    const auto cause = problem_cause(body);
    if ((status == 504 && (cause == "UE_NOT_REACHABLE" || cause == "UE_NOT_RESPONDING")) ||
        (status == 403 && cause == "UE_IN_NON_ALLOWED_AREA")) {
        return AmfAnswer::kUnreachable;
    }
    if (status == 409 && (cause == "HIGHER_PRIORITY_REQUEST_ONGOING" ||
                          cause == "TEMPORARY_REJECT_REGISTRATION_ONGOING" ||
                          cause == "TEMPORARY_REJECT_HANDOVER_ONGOING")) {
        return AmfAnswer::kTemporary;
    }
    return AmfAnswer::kFailed;
}

void SessionRefBySeid::put(std::uint64_t cp_seid, std::string sm_context_ref) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        refs_[cp_seid] = std::move(sm_context_ref);
    }
    if (then_) {
        then_(cp_seid);
    }
}

std::optional<std::string> SessionRefBySeid::get(std::uint64_t cp_seid) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = refs_.find(cp_seid);
    if (it == refs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void SessionRefBySeid::remove(std::uint64_t cp_seid) {
    std::lock_guard<std::mutex> lock(mutex_);
    refs_.erase(cp_seid);
}

} // namespace smf::dl_paging
