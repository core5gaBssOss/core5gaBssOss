#include "ngap_handover.hpp"

#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <string>
#include <utility>

#include "aka_crypto/kdf.hpp"
#include "event_exposure.hpp"
#include "handover_messages.hpp"
#include "li_location.hpp"
#include "li_poi.hpp"
#include "paging.hpp"
#include "slice_admission.hpp"

extern "C" {
#include <CauseRadioNetwork.h>
}

namespace amf::ngap {

namespace {

constexpr auto kTargetAnswerTimeout = std::chrono::seconds(10);

// In the UE context, from the HANDOVER REQUEST to the end of the handover.
constexpr const char* kHandover = "handover";
constexpr const char* kSourceGnb = "sourceGnbId";
constexpr const char* kSourceRanUeId = "sourceRanUeId";
constexpr const char* kTargetGnb = "targetGnbId";
constexpr const char* kTargetRanUeId = "targetRanUeId"; // once the target has given it

struct KnownUe {
    std::uint32_t tmsi = 0;
    UeSecurityContext context;
};

std::optional<KnownUe> find_ue(const HandoverServices& services, std::uint64_t amf_ue_id) {
    const auto tmsi = services.amf_ue_id_index.get(static_cast<unsigned long>(amf_ue_id));
    if (!tmsi.has_value()) {
        return std::nullopt;
    }
    auto context = services.ue_security_contexts.get(*tmsi);
    if (!context.has_value() || context->supi.empty()) {
        return std::nullopt;
    }
    return KnownUe{*tmsi, std::move(*context)};
}

Nssai allowed_slices(const HandoverServices& services, const UeSecurityContext& ue) {
    return allowed_nssai_of(ue, services.peers.supported_slices);
}

// The SMF's answer to an UpdateSMContext (TS 29.502 5.2.2.3) of a handover.
struct SmfAnswer {
    bool ok = false;
    std::string n2_type; // n2SmInfoType, empty without N2 SM information
    Bytes n2;
};

SmfAnswer read_answer(const sbi_core::http2::ClientResponse& response) {
    SmfAnswer out;
    out.ok = response.status == 200 || response.status == 204;
    const auto type = response.headers.find("content-type");
    if (type == response.headers.end() ||
        !sbi_core::multipart::is_multipart_related(type->second)) {
        return out;
    }
    const auto parts = sbi_core::multipart::parse(type->second, response.body);
    if (!parts.has_value() || parts->empty()) {
        return out;
    }
    const auto root = nlohmann::json::parse((*parts)[0].body, nullptr, false);
    if (!root.is_object() || !root.contains("n2SmInfo") || !root.contains("n2SmInfoType")) {
        return out;
    }
    const auto id = root.at("n2SmInfo").value("contentId", std::string{});
    for (const auto& part : *parts) {
        if (part.content_id == id) {
            out.n2_type = root.at("n2SmInfoType").get<std::string>();
            out.n2.assign(part.body.begin(), part.body.end());
        }
    }
    return out;
}

SmfAnswer update_sm_context(const HandoverServices& services,
                            const nlohmann::json& ue_context,
                            const std::string& supi,
                            const std::string& pdu_session_id,
                            nlohmann::json update,
                            const Bytes& n2 = {}) {
    const auto what = update.value("n2SmInfoType", "hoState " + update.value("hoState", ""));
    const auto refs = ue_context.find("smContextRefs");
    if (refs == ue_context.end() || !refs->contains(pdu_session_id)) {
        spdlog::warn("amf-ngap: no SM context known for SUPI {} pduSessionId={}, {} not sent",
                     supi,
                     pdu_session_id,
                     what);
        return {};
    }
    const auto token = services.smf_oauth.get_bearer_token();
    if (!token.has_value()) {
        spdlog::error("amf-ngap: no SMF access token for {}: {}", what, token.error());
        return {};
    }
    sbi_core::http2::ClientRequest request;
    request.method = "POST";
    request.url =
        sm_context_uri(services.peers, refs->at(pdu_session_id).get<std::string>()) + "/modify";
    request.headers.emplace("authorization", "Bearer " + *token);
    if (n2.empty()) {
        request.headers.emplace("content-type", "application/json");
        request.body = update.dump();
    } else {
        update["n2SmInfo"]["contentId"] = "n2SmInfo";
        sbi_core::multipart::Part json_part;
        json_part.content_type = "application/json";
        json_part.body = update.dump();
        sbi_core::multipart::Part n2_part;
        n2_part.content_type = "application/vnd.3gpp.ngap";
        n2_part.content_id = "n2SmInfo";
        n2_part.body.assign(n2.begin(), n2.end());
        const auto encoded = sbi_core::multipart::encode({json_part, n2_part});
        request.headers.emplace("content-type", encoded.content_type_header);
        request.body = encoded.body;
    }
    const auto response = services.smf_client.send(request);
    if (!response.has_value()) {
        spdlog::error("amf-ngap: SMF did not answer {} for SUPI {} pduSessionId={}: {}",
                      what,
                      supi,
                      pdu_session_id,
                      response.error());
        return {};
    }
    auto answer = read_answer(*response);
    if (!answer.ok) {
        spdlog::warn("amf-ngap: SMF answered {} to {} for SUPI {} pduSessionId={}",
                     response->status,
                     what,
                     supi,
                     pdu_session_id);
    }
    return answer;
}

// Tells the SMF of every session how the handover ended. A session that was not in it stays as it
// is; its SMF only notes the state.
void tell_smfs(const HandoverServices& services,
               const nlohmann::json& ue_context,
               const std::string& supi,
               const char* ho_state) {
    const auto refs = ue_context.find("smContextRefs");
    if (refs == ue_context.end()) {
        return;
    }
    for (const auto& [pdu_session_id, ref] : refs->items()) {
        update_sm_context(services, ue_context, supi, pdu_session_id, {{"hoState", ho_state}});
    }
}

void forget_handover(const HandoverServices& services, const std::string& supi) {
    services.ue_contexts.change(
        supi, [](nlohmann::json& c) { c.erase(kHandover); }, /*create=*/false);
}

// Sends a UE CONTEXT RELEASE COMMAND to the gNB that `gnb` names in a stored handover.
bool release_at_gnb(GnbAssociationRegistry& gnbs,
                    const nlohmann::json& handover,
                    const char* gnb,
                    const char* ran_ue_id,
                    std::uint64_t amf_ue_id,
                    const Bytes& cause) {
    if (!handover.contains(gnb)) {
        return false;
    }
    std::optional<std::uint32_t> at_gnb;
    if (handover.contains(ran_ue_id)) {
        at_gnb = handover.at(ran_ue_id).get<std::uint32_t>();
    }
    const auto release = encode_ue_context_release(amf_ue_id, at_gnb, cause);
    return !release.empty() && gnbs.send(handover.at(gnb).get<Bytes>(), release);
}

// The UE is at `assoc`: what goes down to it goes there, and who follows its location is told.
void note_arrival(const HandoverServices& services,
                  ngap_core::SctpSocket& assoc,
                  const ArrivedUe& ue,
                  const ConcreteProtocolIE_Container* ies) {
    const auto& context = ue.context;
    const auto& supi = context.supi;
    NgapUeRegistry::Entry entry;
    entry.socket = &assoc;
    entry.amf_ue_id = static_cast<std::uint32_t>(ue.amf_ue_id);
    entry.ran_ue_id = ue.ran_ue_id;
    entry.knas_int = aka_crypto::derive_knas_int(context.kamf, context.nas_algorithms.integrity);
    entry.knas_enc = aka_crypto::derive_knas_enc(context.kamf, context.nas_algorithms.ciphering);
    entry.next_downlink_count =
        services.ue_ngap_registry.next_downlink_count(supi).value_or(context.downlink_count);
    entry.tmsi = ue.tmsi;
    services.ue_ngap_registry.register_ue(supi, entry);

    const auto location = user_location_from_ies(ies);
    // ADR-0656: the TAI paging uses.
    if (paging::PagingStore* store = paging_store(); store != nullptr) {
        if (const auto tai = paging::nr_tai_from_ies(ies)) {
            store->note_location(supi, *tai);
        }
    }
    // ADR-0651: Namf_EventExposure LOCATION_REPORT.
    if (EventExposureNotifier* notifier = event_notifier();
        notifier != nullptr && location.has_value()) {
        if (auto sbi_location = to_sbi_user_location(*location)) {
            UeEvent event;
            event.kind = UeEvent::Kind::LocationChanged;
            event.supi = supi;
            event.location = std::move(sbi_location);
            event.at = std::chrono::system_clock::now();
            notifier->on_event(std::move(event));
        }
    }
    // ADR-0440, ADR-0461: TS 33.128 6.2.2.2.4 names both the N2 Handover Notify and the N2 Path
    // Switch Request as events that give an AMFLocationUpdate.
    if (LiPoi* poi = li_poi(); poi != nullptr) {
        if (location.has_value()) {
            poi->note_location(supi, *location);
        }
        if (poi->is_target(supi)) {
            if (location.has_value()) {
                poi->report_location_update(supi, *location);
            } else {
                spdlog::warn("amf-li-poi: UserLocationInformation is an unmodelled branch -- "
                             "AMFLocationUpdate not emitted");
            }
        }
    }
}

} // namespace

void handle_handover_required(const HandoverServices& services,
                              ngap_core::SctpSocket& source_assoc,
                              const std::optional<std::vector<std::uint8_t>>& source_gnb_id,
                              const InitiatingMessage_t& msg) {
    const auto required = parse_handover_required(msg);
    if (!required.has_value()) {
        spdlog::warn("amf-ngap: HandoverRequired without its mandatory IEs, ignoring");
        return;
    }
    const auto fail = [&](const Bytes& cause, const char* why) {
        spdlog::warn(
            "amf-ngap: handover of AMF-UE-NGAP-ID={} not prepared: {}", required->amf_ue_id, why);
        source_assoc.send(
            encode_handover_preparation_failure(required->amf_ue_id, required->ran_ue_id, cause));
    };
    if (required->target_gnb_id.empty()) {
        fail(radio_network_cause(CauseRadioNetwork_unknown_targetID), "the target is no gNB");
        return;
    }
    const auto ue = find_ue(services, required->amf_ue_id);
    if (!ue.has_value()) {
        fail(radio_network_cause(CauseRadioNetwork_unknown_local_UE_NGAP_ID), "unknown UE");
        return;
    }
    const auto& supi = ue->context.supi;
    const auto ue_context =
        services.ue_contexts.get(supi).value_or(nlohmann::json(nlohmann::json::object()));
    spdlog::info("amf-ngap: HandoverRequired for SUPI {}, AMF-UE-NGAP-ID={}, {} PDU session(s)",
                 supi,
                 required->amf_ue_id,
                 required->sessions.size());
    // From here on the SMFs know of the handover: a failure takes it back.
    const auto give_up = [&](const Bytes& cause, const char* why) {
        tell_smfs(services, ue_context, supi, "CANCELLED");
        forget_handover(services, supi);
        fail(cause, why);
    };
    const auto target_failure =
        radio_network_cause(CauseRadioNetwork_ho_failure_in_target_5GC_ngran_node_or_target_system);

    // TS 23.502 4.9.1.3.2 steps 4 to 7: what the target gNB needs of each session.
    HandoverRequest request;
    std::vector<SessionTransfer> to_release;
    for (const auto& session : required->sessions) {
        const auto id = std::to_string(session.pdu_session_id);
        auto answer =
            update_sm_context(services,
                              ue_context,
                              supi,
                              id,
                              {{"n2SmInfoType", "HANDOVER_REQUIRED"}, {"hoState", "PREPARING"}},
                              session.transfer);
        if (!answer.ok || answer.n2_type != "PDU_RES_SETUP_REQ") {
            to_release.push_back({session.pdu_session_id,
                                  handover_preparation_unsuccessful_transfer(
                                      CauseRadioNetwork_unknown_PDU_session_ID)});
            continue;
        }
        request.sessions.push_back({session.pdu_session_id,
                                    recorded_session_slice(std::optional(ue_context),
                                                           id,
                                                           services.peers.supported_slices.front()),
                                    std::move(answer.n2)});
    }
    if (request.sessions.empty()) {
        give_up(target_failure, "no SMF could prepare a session");
        return;
    }

    // Steps 9 and 10.
    request.amf_ue_id = required->amf_ue_id;
    request.type = required->type;
    request.cause = required->cause;
    request.security_capabilities = ngap_security_capabilities(ue->context.ue_security_capability);
    request.keys = services.ue_security_contexts.next_as_keys(ue->tmsi, ue->context);
    request.allowed_nssai = allowed_slices(services, ue->context);
    request.plmn = services.plmn;
    request.amf_region_id = services.amf_region_id;
    request.amf_set_id = services.amf_set_id;
    request.amf_pointer = services.amf_pointer;
    request.source_to_target = required->source_to_target;
    request.time = access_time_of(ue_context);
    const auto request_bytes = encode_handover_request(request);
    if (request_bytes.empty()) {
        give_up(target_failure, "the HandoverRequest could not be encoded");
        return;
    }
    nlohmann::json handover = {{kSourceRanUeId, required->ran_ue_id},
                               {kTargetGnb, required->target_gnb_id}};
    if (source_gnb_id.has_value()) {
        handover[kSourceGnb] = *source_gnb_id;
    }
    const auto remember = [&] {
        services.ue_contexts.change(
            supi, [&](nlohmann::json& c) { c[kHandover] = handover; }, /*create=*/true);
    };
    remember();
    const auto reply_bytes = services.gnb_associations.send_and_await_reply(
        required->target_gnb_id, required->amf_ue_id, request_bytes, kTargetAnswerTimeout);
    if (!reply_bytes.has_value()) {
        // A late answer finds no one: the target is told to drop what it may have reserved.
        release_at_gnb(services.gnb_associations,
                       handover,
                       kTargetGnb,
                       kTargetRanUeId,
                       required->amf_ue_id,
                       radio_network_cause(CauseRadioNetwork_handover_cancelled));
        give_up(radio_network_cause(CauseRadioNetwork_ho_target_not_allowed),
                "the target gNB is not connected or did not answer");
        return;
    }
    const auto reply = parse_handover_reply(*reply_bytes);
    if (!reply.has_value() || !reply->accepted) {
        give_up(!reply.has_value()     ? protocol_semantic_error()
                : reply->cause.empty() ? target_failure
                                       : reply->cause,
                "the target gNB refused");
        return;
    }
    handover[kTargetRanUeId] = reply->ran_ue_id;
    remember();

    // Steps 11a to 11f.
    HandoverCommand command;
    for (const auto& session : reply->admitted) {
        auto answer =
            update_sm_context(services,
                              ue_context,
                              supi,
                              std::to_string(session.pdu_session_id),
                              {{"n2SmInfoType", "HANDOVER_REQ_ACK"}, {"hoState", "PREPARED"}},
                              session.transfer);
        if (answer.ok && answer.n2_type == "HANDOVER_CMD") {
            command.sessions.push_back({session.pdu_session_id, std::move(answer.n2)});
        } else {
            to_release.push_back(
                {session.pdu_session_id,
                 handover_preparation_unsuccessful_transfer(CauseRadioNetwork_unspecified)});
        }
    }
    for (const auto& session : reply->failed) {
        auto answer = update_sm_context(services,
                                        ue_context,
                                        supi,
                                        std::to_string(session.pdu_session_id),
                                        {{"n2SmInfoType", "HANDOVER_RES_ALLOC_FAIL"}},
                                        session.transfer);
        to_release.push_back(
            {session.pdu_session_id,
             answer.n2_type == "HANDOVER_PREP_FAIL"
                 ? std::move(answer.n2)
                 : handover_preparation_unsuccessful_transfer(CauseRadioNetwork_unspecified)});
    }
    if (command.sessions.empty()) {
        release_at_gnb(services.gnb_associations,
                       handover,
                       kTargetGnb,
                       kTargetRanUeId,
                       required->amf_ue_id,
                       radio_network_cause(CauseRadioNetwork_handover_cancelled));
        give_up(target_failure, "no session is left");
        return;
    }
    command.amf_ue_id = required->amf_ue_id;
    command.ran_ue_id = required->ran_ue_id;
    command.type = required->type;
    command.to_release = std::move(to_release);
    command.target_to_source = reply->target_to_source;
    source_assoc.send(encode_handover_command(command));
    spdlog::info("amf-ngap: sent HandoverCommand for SUPI {}: {} PDU session(s) go to the target "
                 "gNB, {} do not (NCC={})",
                 supi,
                 command.sessions.size(),
                 command.to_release.size(),
                 request.keys.ncc);
}

std::optional<ArrivedUe> handle_handover_notify(const HandoverServices& services,
                                                ngap_core::SctpSocket& target_assoc,
                                                const InitiatingMessage_t& msg) {
    const auto ids = parse_handover_notify(msg);
    if (!ids.has_value()) {
        spdlog::warn("amf-ngap: HandoverNotify without its mandatory IEs, ignoring");
        return std::nullopt;
    }
    auto ue = find_ue(services, ids->amf_ue_id);
    if (!ue.has_value()) {
        spdlog::warn("amf-ngap: HandoverNotify for an unknown AMF-UE-NGAP-ID={}, ignoring",
                     ids->amf_ue_id);
        return std::nullopt;
    }
    const auto supi = ue->context.supi;
    const auto ue_context =
        services.ue_contexts.get(supi).value_or(nlohmann::json(nlohmann::json::object()));
    const auto handover = ue_context.value(kHandover, nlohmann::json(nlohmann::json::object()));
    if (handover.value(kTargetRanUeId, std::int64_t{-1}) != std::int64_t{ids->ran_ue_id}) {
        spdlog::warn("amf-ngap: HandoverNotify for SUPI {} with RAN-UE-NGAP-ID={}, which is not "
                     "the one of a prepared handover, ignoring",
                     supi,
                     ids->ran_ue_id);
        return std::nullopt;
    }
    spdlog::info("amf-ngap: HandoverNotify: SUPI {} has arrived, AMF-UE-NGAP-ID={}, new "
                 "RAN-UE-NGAP-ID={}",
                 supi,
                 ids->amf_ue_id,
                 ids->ran_ue_id);

    // TS 23.502 4.9.1.3.3 step 7: first the user plane, then everything else.
    tell_smfs(services, ue_context, supi, "COMPLETED");
    forget_handover(services, supi);
    ArrivedUe arrived{ids->amf_ue_id, ids->ran_ue_id, ue->tmsi, std::move(ue->context)};
    note_arrival(services, target_assoc, arrived, msg.value.choice.HandoverNotify.protocolIEs);

    // Steps 2b and 14a: the source gNB may still have packets to forward.
    services.run_after(
        services.peers.handover_source_release,
        [&gnbs = services.gnb_associations, handover, amf_ue_id = ids->amf_ue_id, supi] {
            const bool sent =
                release_at_gnb(gnbs,
                               handover,
                               kSourceGnb,
                               kSourceRanUeId,
                               amf_ue_id,
                               radio_network_cause(CauseRadioNetwork_successful_handover));
            spdlog::info("amf-ngap: {} the UE context of SUPI {} at the source gNB",
                         sent ? "releasing" : "no association left to release",
                         supi);
        });
    return arrived;
}

void handle_handover_cancel(const HandoverServices& services,
                            ngap_core::SctpSocket& source_assoc,
                            const InitiatingMessage_t& msg) {
    const auto ids = parse_handover_cancel(msg);
    if (!ids.has_value()) {
        spdlog::warn("amf-ngap: HandoverCancel without its mandatory IEs, ignoring");
        return;
    }
    const auto ue = find_ue(services, ids->amf_ue_id);
    const auto ue_context =
        ue.has_value() ? services.ue_contexts.get(ue->context.supi) : std::nullopt;
    if (ue_context.has_value() && ue_context->contains(kHandover)) {
        const auto& supi = ue->context.supi;
        tell_smfs(services, *ue_context, supi, "CANCELLED");
        const bool released =
            release_at_gnb(services.gnb_associations,
                           ue_context->at(kHandover),
                           kTargetGnb,
                           kTargetRanUeId,
                           ids->amf_ue_id,
                           radio_network_cause(CauseRadioNetwork_handover_cancelled));
        forget_handover(services, supi);
        spdlog::info("amf-ngap: handover of SUPI {} cancelled, {}",
                     supi,
                     released ? "its context at the target gNB is released"
                              : "the target gNB has no association any more");
    } else {
        spdlog::warn("amf-ngap: HandoverCancel for AMF-UE-NGAP-ID={}, which has no handover",
                     ids->amf_ue_id);
    }
    source_assoc.send(encode_handover_cancel_acknowledge(*ids));
}

std::optional<ArrivedUe> handle_path_switch_request(const HandoverServices& services,
                                                    ngap_core::SctpSocket& target_assoc,
                                                    const InitiatingMessage_t& msg) {
    const auto request = parse_path_switch_request(msg);
    if (!request.has_value()) {
        spdlog::warn("amf-ngap: PathSwitchRequest without its mandatory IEs, ignoring");
        return std::nullopt;
    }
    auto ue = find_ue(services, request->amf_ue_id);
    if (!ue.has_value()) {
        spdlog::warn("amf-ngap: PathSwitchRequest for an unknown AMF-UE-NGAP-ID={}",
                     request->amf_ue_id);
        target_assoc.send(encode_error_indication_unknown_ue(request->ran_ue_id));
        return std::nullopt;
    }
    const auto& supi = ue->context.supi;
    const auto ue_context =
        services.ue_contexts.get(supi).value_or(nlohmann::json(nlohmann::json::object()));

    // TS 23.502 4.9.1.2.2 steps 2 to 6, for each session.
    PathSwitchAcknowledge acknowledge;
    acknowledge.ue = {request->amf_ue_id, request->ran_ue_id};
    const auto not_switched = [&](long pdu_session_id, SmfAnswer& answer) {
        acknowledge.released.push_back(
            {pdu_session_id,
             answer.n2_type == "PATH_SWITCH_REQ_FAIL"
                 ? std::move(answer.n2)
                 : path_switch_unsuccessful_transfer(CauseRadioNetwork_unspecified)});
    };
    for (const auto& session : request->sessions) {
        auto answer = update_sm_context(services,
                                        ue_context,
                                        supi,
                                        std::to_string(session.pdu_session_id),
                                        {{"n2SmInfoType", "PATH_SWITCH_REQ"}},
                                        session.transfer);
        if (answer.ok && answer.n2_type == "PATH_SWITCH_REQ_ACK") {
            acknowledge.switched.push_back({session.pdu_session_id, std::move(answer.n2)});
        } else {
            not_switched(session.pdu_session_id, answer);
        }
    }
    for (const auto& session : request->failed) {
        auto answer = update_sm_context(services,
                                        ue_context,
                                        supi,
                                        std::to_string(session.pdu_session_id),
                                        {{"n2SmInfoType", "PATH_SWITCH_SETUP_FAIL"}},
                                        session.transfer);
        not_switched(session.pdu_session_id, answer);
    }
    if (acknowledge.switched.empty()) { // step 7
        spdlog::warn("amf-ngap: no PDU session of SUPI {} was switched, PathSwitchRequestFailure",
                     supi);
        target_assoc.send(encode_path_switch_failure(acknowledge.ue, acknowledge.released));
        return std::nullopt;
    }
    acknowledge.keys = services.ue_security_contexts.next_as_keys(ue->tmsi, ue->context);
    acknowledge.allowed_nssai = allowed_slices(services, ue->context);
    acknowledge.time = access_time_of(ue_context);
    // TS 33.501 6.7.3.1: the source gNB may have lied to the target about the UE.
    if (const auto known = ngap_security_capabilities(ue->context.ue_security_capability);
        known.has_value() && *known != request->security_capabilities) {
        spdlog::warn("amf-ngap: PathSwitchRequest of SUPI {} names other UE security capabilities "
                     "than the UE's, the gNB gets the right ones",
                     supi);
        acknowledge.security_capabilities = known;
    }
    target_assoc.send(encode_path_switch_acknowledge(acknowledge));
    spdlog::info("amf-ngap: sent PathSwitchRequestAcknowledge for SUPI {}, AMF-UE-NGAP-ID={}, new "
                 "RAN-UE-NGAP-ID={}: {} PDU session(s) switched, {} not (NCC={})",
                 supi,
                 request->amf_ue_id,
                 request->ran_ue_id,
                 acknowledge.switched.size(),
                 acknowledge.released.size(),
                 acknowledge.keys.ncc);
    ArrivedUe arrived{request->amf_ue_id, request->ran_ue_id, ue->tmsi, std::move(ue->context)};
    note_arrival(services, target_assoc, arrived, msg.value.choice.PathSwitchRequest.protocolIEs);
    return arrived;
}

} // namespace amf::ngap
