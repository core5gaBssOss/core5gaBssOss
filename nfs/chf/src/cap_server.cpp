#include "cap_server.hpp"

#include <spdlog/spdlog.h>

#include "cap_core/cap_dictionary.hpp"
#include "cap_core/cap_operations.hpp"
#include "protocol_attributes.hpp"
#include "rating_evidence.hpp"
#include "ss7_core/m3ua_asp.hpp"
#include "ss7_core/m3ua_dictionary.hpp"
#include "ss7_core/m3ua_header.hpp"
#include "ss7_core/m3ua_protocol_data.hpp"
#include "ss7_core/m3ua_tlv.hpp"
#include "ss7_core/sccp_dictionary.hpp"
#include "ss7_core/sccp_udt.hpp"
#include "tbcd_core/tbcd.hpp"
#include "tcap_core/component.hpp"
#include "tcap_core/dialogue_portion.hpp"
#include "tcap_core/message.hpp"

namespace chf {

namespace {

void send_m3ua(ss7_core::SctpSocket& sock,
               std::uint8_t message_class,
               std::uint8_t message_type,
               const std::vector<std::uint8_t>& body) {
    auto msg = ss7_core::encode_m3ua_header({message_class, message_type},
                                            static_cast<std::uint32_t>(body.size()));
    msg.insert(msg.end(), body.begin(), body.end());
    sock.send(msg);
}

struct ReceivedM3ua {
    ss7_core::M3uaHeader header;
    std::vector<std::uint8_t> payload;
};

std::optional<ReceivedM3ua> receive_m3ua(ss7_core::SctpSocket& sock) {
    const auto bytes = sock.receive();
    if (bytes.empty()) {
        return std::nullopt;
    }
    std::size_t offset = 0;
    std::uint32_t payload_length = 0;
    const auto header = ss7_core::decode_m3ua_header(bytes, offset, payload_length);
    if (!header.has_value()) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                      bytes.end());
    if (payload.size() != payload_length) {
        return std::nullopt;
    }
    return ReceivedM3ua{*header, std::move(payload)};
}

// Real M3UA ASPSM/ASPTM activation handshake, responder role (this side receives ASP Up/ASP
// Active from the peer and acknowledges -- RFC 4666 §3.5/§3.7).
bool do_asp_handshake_responder(ss7_core::SctpSocket& sock) {
    using namespace ss7_core;

    const auto up = receive_m3ua(sock);
    if (!up.has_value() || up->header.message_class != dictionary::MessageClass::kAspsm ||
        up->header.message_type != dictionary::AspsmMessageType::kAspUp) {
        return false;
    }
    send_m3ua(sock,
              dictionary::MessageClass::kAspsm,
              dictionary::AspsmMessageType::kAspUpAck,
              encode_asp_state_message(dictionary::AspsmMessageType::kAspUpAck, {}));

    const auto active = receive_m3ua(sock);
    if (!active.has_value() || active->header.message_class != dictionary::MessageClass::kAsptm ||
        active->header.message_type != dictionary::AsptmMessageType::kAspActive) {
        return false;
    }
    AspTrafficMessage ack_msg;
    ack_msg.traffic_mode_type = dictionary::TrafficModeType::kOverride;
    send_m3ua(sock,
              dictionary::MessageClass::kAsptm,
              dictionary::AsptmMessageType::kAspActiveAck,
              encode_asp_traffic_message(dictionary::AsptmMessageType::kAspActiveAck, ack_msg));
    return true;
}

// Unwraps an M3UA DATA message down to the real SCCP UDT it carries, or std::nullopt on any
// malformed layer.
std::optional<ss7_core::SccpUdt> unwrap_to_sccp(const ReceivedM3ua& msg) {
    if (msg.header.message_class != ss7_core::dictionary::MessageClass::kTransfer ||
        msg.header.message_type != ss7_core::dictionary::TransferMessageType::kData) {
        return std::nullopt;
    }
    const auto tlvs = ss7_core::decode_m3ua_tlvs(msg.payload);
    if (!tlvs.has_value()) {
        return std::nullopt;
    }
    const auto* pd_tlv =
        ss7_core::find_m3ua_tlv(*tlvs, ss7_core::dictionary::ParamTag::kProtocolData);
    if (pd_tlv == nullptr) {
        return std::nullopt;
    }
    const auto proto_data = ss7_core::decode_m3ua_protocol_data(pd_tlv->value);
    if (!proto_data.has_value()) {
        return std::nullopt;
    }
    return ss7_core::decode_sccp_udt(proto_data->user_protocol_data);
}

// Wraps a real TCAP message (already-encoded bytes) into a real SCCP UDT (addressed
// calling=gsmSCF/HLR-analogue role reversed for the response: calling=SSF's own called SSN,
// called=SSF's own calling SSN -- real SCCP UDT response convention, addresses swapped) then a
// real M3UA DATA message, and sends it.
void send_tcap(ss7_core::SctpSocket& sock, const std::vector<std::uint8_t>& tcap_bytes) {
    ss7_core::SccpUdt udt;
    udt.protocol_class = ss7_core::dictionary::ProtocolClass::kClass0;
    udt.called_party.ssn_present = true;
    udt.called_party.ssn = ss7_core::dictionary::SubsystemNumber::kMsc;
    udt.calling_party.ssn_present = true;
    udt.calling_party.ssn = ss7_core::dictionary::SubsystemNumber::kHlr; // gsmSCF role, reusing
                                                                         // the real HLR SSN slot
                                                                         // (no dedicated gsmSCF
                                                                         // SSN constant exists in
                                                                         // sccp_dictionary.hpp)
    udt.data = tcap_bytes;
    const auto sccp_bytes = ss7_core::encode_sccp_udt(udt);

    ss7_core::M3uaProtocolData proto_data;
    proto_data.opc = 2;
    proto_data.dpc = 1;
    proto_data.si = ss7_core::dictionary::ServiceIndicator::kSccp;
    proto_data.ni = 2;
    proto_data.sls = 0;
    proto_data.user_protocol_data = sccp_bytes;
    const auto proto_data_bytes = ss7_core::encode_m3ua_protocol_data(proto_data);

    ss7_core::M3uaTlv pd_tlv;
    pd_tlv.tag = ss7_core::dictionary::ParamTag::kProtocolData;
    pd_tlv.value = proto_data_bytes;
    std::vector<std::uint8_t> tlv_bytes;
    ss7_core::encode_m3ua_tlv(tlv_bytes, pd_tlv);

    send_m3ua(sock,
              ss7_core::dictionary::MessageClass::kTransfer,
              ss7_core::dictionary::TransferMessageType::kData,
              tlv_bytes);
}

} // namespace

CapServer::CapServer(std::uint16_t port,
                     sbi_core::http2::TlsConfig client_tls,
                     ChargingDataStore& charging_data_store,
                     CreditSessions& credit_sessions,
                     CdrWriter& cdr_writer,
                     RatingDecisionStore& rating_decision_store,
                     CatalogSnapshot& catalog_snapshot,
                     opentelemetry::metrics::Counter<std::uint64_t>* grant_counter,
                     opentelemetry::metrics::Counter<std::uint64_t>* reserve_rejected_counter,
                     opentelemetry::metrics::Counter<std::uint64_t>* initial_dp_counter,
                     opentelemetry::metrics::Counter<std::uint64_t>* apply_charging_counter)
    : client_tls_(std::move(client_tls)), charging_data_store_(charging_data_store),
      credit_sessions_(credit_sessions), cdr_writer_(cdr_writer),
      rating_decision_store_(rating_decision_store), catalog_snapshot_(catalog_snapshot),
      grant_counter_(grant_counter), reserve_rejected_counter_(reserve_rejected_counter),
      initial_dp_counter_(initial_dp_counter), apply_charging_counter_(apply_charging_counter) {
    listener_.bind_and_listen("0.0.0.0", port);
    accept_thread_ = std::thread(&CapServer::accept_loop, this);
}

CapServer::~CapServer() {
    stop_ = true;
    // ADR-0786 (TSan, train 3): wake the blocked accept() without closing the socket under it,
    // join the accept thread, and only then close. close() from here while accept() ran was a
    // data race on the fd (ss7_core::SctpSocket::wake).
    listener_.wake();
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    listener_.close();
}

void CapServer::set_tps_limit(double sustained_tps, double burst_capacity) {
    if (sustained_tps <= 0.0) {
        rate_limit_.store(nullptr, std::memory_order_release);
        rate_limit_owner_.reset();
        return;
    }
    rate_limit_owner_ = std::make_unique<sbi_core::TokenBucket>(sustained_tps, burst_capacity);
    // Release/acquire, not relaxed: a connection thread that sees this pointer must also see the
    // fully-constructed bucket behind it.
    rate_limit_.store(rate_limit_owner_.get(), std::memory_order_release);
}

void CapServer::accept_loop() {
    while (!stop_) {
        try {
            auto conn = listener_.accept();
            // ADR-0450: this try/catch only ever guarded accept() itself (SCTP's own throwing
            // API, unlike Boost.Asio TCP's error_code style) -- handle_connection runs on its own
            // detached thread below, outside this try entirely, so it had no exception boundary of
            // its own. Wrapped the same way as DiameterServer::accept_loop: one uncaught exception
            // from real protocol logic used to call std::terminate() and kill the whole CHF
            // process over one connection. Wrapping at the spawn site (not inside handle_connection
            // itself) still lets stack unwinding run every local RAII destructor before this catch.
            std::thread([this, conn = std::move(conn)]() mutable {
                try {
                    handle_connection(std::move(conn));
                } catch (const std::exception& e) {
                    spdlog::error("chf: CAP connection handler threw unexpectedly -- closing "
                                  "this connection only, not the whole process: {}",
                                  e.what());
                } catch (...) {
                    spdlog::error("chf: CAP connection handler threw a non-std::exception -- "
                                  "closing this connection only, not the whole process");
                }
            }).detach();
        } catch (const std::exception& e) {
            if (!stop_) {
                spdlog::warn("chf: CAP accept() failed: {}", e.what());
            }
        }
    }
}

namespace {

constexpr std::size_t kMaxCalls = 65536; // at once on one association

struct CapCall {
    std::string ref; // of the charging session
    std::string supi;
    std::int64_t rating_group = 0;
    std::int64_t reported_seconds = 0; // the periodic reports so far (ADR-0955)
    std::int64_t sequence = 1;         // of its CDR rows
    nlohmann::json attributes = nlohmann::json::object();
    std::vector<std::uint8_t> peer_transaction_id;
};

// Ends the call and its dialogue.
void release_call(ss7_core::SctpSocket& socket, const std::vector<std::uint8_t>& peer) {
    tcap_core::Invoke release;
    release.invoke_id = 1;
    release.operation_code.local = cap_core::Opcode::kReleaseCall;
    // Cause of Q.850: 31, normal unspecified, the value that TS 29.078 names for ReleaseCall.
    release.parameter = cap_core::encode_release_call_arg({0x80, 0x9F});
    tcap_core::TcEnd end;
    end.destination_transaction_id = peer;
    end.components.push_back(tcap_core::encode_invoke(release));
    send_tcap(socket, tcap_core::encode_tc_end(end));
}

} // namespace

void CapServer::handle_connection(ss7_core::SctpSocket socket) {
    spdlog::info("chf: real CAP (gsmSSF) peer connected");

    if (!do_asp_handshake_responder(socket)) {
        spdlog::warn("chf: CAP peer failed the real M3UA ASPSM/ASPTM handshake");
        return;
    }

    sbi_core::http2::Client catalog_client(client_tls_);
    sbi_core::http2::Client balance_client(client_tls_);

    // ADR-0985: an MSC has all its calls on one association; each is a TCAP dialogue, known here by
    // the transaction ID that the CHF gave it.
    std::map<std::vector<std::uint8_t>, CapCall> calls;
    std::uint32_t last_transaction = 0;

    // Settles the call at `elapsed_seconds` and writes its final CDR.
    const auto settle = [&](CapCall& call, std::int64_t elapsed_seconds) {
        chf::CdrRecord cdr{};
        cdr.charging_data_ref = call.ref;
        cdr.invocation_sequence_number = ++call.sequence;
        cdr.service_type = "ConvergedCharging";
        cdr.operation = "Release";
        cdr.subscriber_identifier = call.supi;
        cdr.nf_consumer_node_functionality = "CAP-gsmSSF";
        cdr.charging_information_type = "CAP";
        cdr.rating_group = call.rating_group;
        cdr.invocation_time_stamp =
            std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        if (credit_sessions_.claim(call.ref, /*expired_only=*/false)) {
            const auto grants = charging_data_store_.get_grants(call.ref);
            // Without a time grant nothing is proportioned: all that is held is charged. A call
            // that nobody answered, or that was refused, costs nothing.
            const auto granted_time = elapsed_seconds > 0
                                          ? grants.total.granted_time
                                          : std::max(grants.total.granted_time, 1.0);
            auto settlement = grants.total; // with its share and conditions (ADR-1001, ADR-1003)
            settlement.granted_time = granted_time;
            settlement.used_time = static_cast<double>(elapsed_seconds);
            const auto debit =
                chf::settle_credit_session(balance_client,
                                           charging_data_store_,
                                           cdr_writer_,
                                           rating_decision_store_,
                                           {settlement},
                                           {},
                                           "CAP-gsmSSF ApplyChargingReport " + call.ref,
                                           std::move(cdr));
            spdlog::info("chf: CAP finalize for {} -- reserved {}, debiting {} (used "
                         "{}s of {}s granted)",
                         call.ref,
                         grants.total.reserved,
                         debit,
                         elapsed_seconds,
                         grants.total.granted_time);
            credit_sessions_.usage().erase(call.ref);
            credit_sessions_.closed(call.ref);
        } else {
            spdlog::warn("chf: CAP final report for {}, which was closed before: its "
                         "time was over",
                         call.ref);
        }
    };

    while (!stop_) {
        const auto msg = receive_m3ua(socket);
        if (!msg.has_value()) {
            spdlog::info("chf: CAP peer association closed");
            return;
        }
        // P15 (ADR-0288): the SS7/M3UA front door's ceiling -- the third and final protocol, after
        // SBI (ADR-0280) and Diameter (ADR-0285). Checked on a received M3UA message, before the
        // SCCP unwrap and the TCAP/CAP decode below, because those are where the real work is.
        //
        // A shed here DROPS the message rather than answering. That is a deliberate difference
        // from the SBI and Diameter ceilings, and the reason is protocol shape, not convenience: a
        // TCAP answer is not a status line, it is a TC-Abort inside a correctly-addressed SCCP/
        // M3UA envelope quoting the peer's own transaction id -- which means decoding the very
        // message being shed and building a reply nearly as expensive as serving it. Dropping is
        // also what a real SS7 node does under congestion: TCAP dialogues are protected by the
        // peer's own invoke timers, which is the mechanism that exists for exactly this.
        if (auto* limiter = rate_limit_.load(std::memory_order_acquire);
            limiter != nullptr && !limiter->try_acquire()) {
            spdlog::warn("chf: CAP message dropped at the configured TPS ceiling -- the peer's own "
                         "TCAP invoke timer is what recovers this dialogue");
            continue;
        }

        const auto udt = unwrap_to_sccp(*msg);
        if (!udt.has_value()) {
            spdlog::warn("chf: CAP peer sent a malformed M3UA/SCCP message, ignoring");
            continue;
        }
        const auto tag = tcap_core::peek_tc_message_tag(udt->data);

        if (tag == tcap_core::MessageTag::kAbort) {
            // The supervision of ADR-0955 closes the session with what was reported so far.
            if (const auto abort = tcap_core::decode_tc_abort(udt->data)) {
                calls.erase(abort->destination_transaction_id);
            }
            continue;
        }
        if (tag == tcap_core::MessageTag::kContinue || tag == tcap_core::MessageTag::kEnd) {
            const bool peer_ended = tag == tcap_core::MessageTag::kEnd;
            std::vector<std::uint8_t> own_id;
            std::vector<tcap_core::Tlv> components;
            if (const auto cont = tcap_core::decode_tc_continue(udt->data); !peer_ended && cont) {
                own_id = cont->destination_transaction_id;
                components = cont->components;
            } else if (const auto end = tcap_core::decode_tc_end(udt->data); peer_ended && end) {
                own_id = end->destination_transaction_id;
                components = end->components;
            }
            const auto known = calls.find(own_id);
            if (known == calls.end()) {
                spdlog::warn("chf: CAP message for no open call, ignoring");
                continue;
            }
            auto& call = known->second;
            bool over = peer_ended;
            for (const auto& comp_tlv : components) {
                const auto comp = tcap_core::decode_component(comp_tlv);
                if (!comp.has_value() || !comp->invoke.has_value() ||
                    !comp->invoke->operation_code.local.has_value()) {
                    continue;
                }
                const auto& evt_invoke = *comp->invoke;
                const auto opcode = *evt_invoke.operation_code.local;

                if (opcode == cap_core::Opcode::kEventReportBcsm) {
                    // Real, correctly-scoped no-op: EventReportBCSM (Class 4, "ALWAYS RESPONDS
                    // FALSE" per TS 29.078 clause 6.1.1) has no real defined response -- logging
                    // the real event is the whole real obligation here.
                    const auto evt = cap_core::decode_event_report_bcsm_arg(evt_invoke.parameter);
                    spdlog::info("chf: real CAP EventReportBCSM received (eventTypeBCSM={})",
                                 evt.has_value() ? evt->event_type_bcsm : -1);
                } else if (opcode == cap_core::Opcode::kApplyChargingReport) {
                    const auto report =
                        cap_core::decode_apply_charging_report_arg(evt_invoke.parameter);
                    if (!report.has_value()) {
                        spdlog::warn("chf: CAP ApplyChargingReport cannot be read, ignoring");
                        continue;
                    }
                    const auto elapsed_seconds = report->elapsed_hundred_ms_units / 10;
                    spdlog::info("chf: real CAP ApplyChargingReport received (SUPI={}, "
                                 "elapsedSeconds={}, legActive={})",
                                 call.supi,
                                 elapsed_seconds,
                                 report->leg_active);

                    // ADR-0298: mid-call re-authorization. `legActive` (CAMEL-CallResult's own
                    // real [2] BOOLEAN DEFAULT TRUE) is what separates a PERIODIC report -- the
                    // call is still up and maxCallPeriodDuration just expired -- from the FINAL
                    // one. Before this, every report was treated as call end, so a call longer
                    // than one charging period was finalized while it was still running and then
                    // carried on unmonitored and unbilled.
                    if (report->leg_active && !peer_ended) {
                        // ADR-0955: a call that was closed gets no further period, and what it
                        // reported is what it costs when no more reports come. A report counts
                        // from the call's start.
                        if (!credit_sessions_.refresh(call.ref, call.sequence + 1)) {
                            spdlog::warn("chf: CAP report for {}, which was closed before: no "
                                         "further charging period granted",
                                         call.ref);
                            release_call(socket, call.peer_transaction_id);
                            over = true;
                            break;
                        }
                        chf::UsedUnits period;
                        period.time =
                            std::max<std::int64_t>(0, elapsed_seconds - call.reported_seconds);
                        period.groups[call.rating_group].time = period.time;
                        credit_sessions_.usage().add_interval(call.ref, call.sequence + 1, period);
                        call.reported_seconds += period.time;
                        // Rate a fresh period against the same rating group, exactly as the
                        // InitialDP did: the same charge_one_usage shared code path, so the
                        // reservation, CDR row and RatingDecision audit all happen for the renewal
                        // too rather than only for the first period.
                        sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging renewal{};
                        renewal.ratingGroup = static_cast<sbi_gen::Uint32>(call.rating_group);
                        const auto renewed = chf::charge_one_usage(catalog_client,
                                                                   balance_client,
                                                                   cdr_writer_,
                                                                   rating_decision_store_,
                                                                   charging_data_store_,
                                                                   grant_counter_,
                                                                   reserve_rejected_counter_,
                                                                   call.ref,
                                                                   "Update",
                                                                   call.supi,
                                                                   "CHF",
                                                                   "",
                                                                   ++call.sequence,
                                                                   renewal,
                                                                   nullptr,
                                                                   nullptr,
                                                                   std::nullopt,
                                                                   call.attributes,
                                                                   &catalog_snapshot_);

                        std::int32_t renewed_duration = 0;
                        if (renewed.reserved && renewed.rating.grant.has_value() &&
                            renewed.rating.grant->time.has_value()) {
                            renewed_duration =
                                static_cast<std::int32_t>(*renewed.rating.grant->time) * 10;
                        }

                        if (renewed_duration <= 0) {
                            // Out of money: the call ends here, and with it the dialogue.
                            spdlog::warn("chf: CAP call of {} is released: no further period",
                                         call.supi);
                            settle(call, elapsed_seconds);
                            release_call(socket, call.peer_transaction_id);
                            over = true;
                            break;
                        }

                        credit_sessions_.refresh(call.ref, call.sequence, renewed_duration / 10);
                        cap_core::ApplyChargingArg renewed_ac;
                        renewed_ac.max_call_period_duration = renewed_duration;

                        tcap_core::Invoke renewed_invoke;
                        renewed_invoke.invoke_id = evt_invoke.invoke_id + 1;
                        renewed_invoke.operation_code.local = cap_core::Opcode::kApplyCharging;
                        renewed_invoke.parameter = cap_core::encode_apply_charging_arg(renewed_ac);

                        tcap_core::TcContinue renewal_cont;
                        renewal_cont.originating_transaction_id = own_id;
                        renewal_cont.destination_transaction_id = call.peer_transaction_id;
                        renewal_cont.components.push_back(tcap_core::encode_invoke(renewed_invoke));
                        send_tcap(socket, tcap_core::encode_tc_continue(renewal_cont));
                        if (apply_charging_counter_ != nullptr) {
                            apply_charging_counter_->Add(1);
                        }
                        spdlog::info("chf: CAP re-authorization granted -- another "
                                     "ApplyCharging sent (maxCallPeriodDuration={} = {}s)",
                                     renewed_duration,
                                     renewed_duration / 10);
                        continue;
                    }

                    // ADR-0304 closes what ADR-0297 had to disclose here. That entry said CAP
                    // could not charge proportionally because the rating engine granted volume or
                    // service units while ApplyChargingReport reports elapsed TIME, and no
                    // seconds-to-octets conversion exists to bridge them. The fix was never a
                    // conversion -- it was making duration a real grant dimension, which C2 did.
                    //
                    // So: when this session holds a TIME grant, the elapsed seconds the gsmSSF
                    // actually reported proportion the debit, exactly as octets do on the HTTP
                    // path. When it does not (a volume-priced offering charged over CAP, which is
                    // an operator configuration choice this code does not prevent), the dimension
                    // mismatch is real and unchanged, and the full reservation is still finalized
                    // -- so the honest behaviour is preserved for exactly the case that used to be
                    // the only case.
                    settle(call, elapsed_seconds);
                    // Real Q.773/TS 29.078 fact: applyChargingReport's real operation definition
                    // is "RESULT FALSE" (Class 2, only ERROR is defined) -- there is no real
                    // successful RESULT payload to send back, so the dialogue closes with an
                    // empty real TC-End, not a ReturnResultLast.
                    if (!peer_ended) {
                        tcap_core::TcEnd end;
                        end.destination_transaction_id = call.peer_transaction_id;
                        send_tcap(socket, tcap_core::encode_tc_end(end));
                    }
                    over = true;
                    break;
                } else {
                    spdlog::info("chf: CAP peer's TC-Continue carried opcode {} (not implemented), "
                                 "ignoring",
                                 opcode);
                }
            }
            if (over) {
                calls.erase(known);
            }
            continue;
        }

        if (!tag.has_value() || *tag != tcap_core::MessageTag::kBegin) {
            spdlog::info("chf: CAP peer sent an unexpected message (tag={}), ignoring",
                         tag.value_or(0));
            continue;
        }

        const auto begin = tcap_core::decode_tc_begin(udt->data);
        if (!begin.has_value() || begin->components.empty()) {
            spdlog::warn("chf: CAP peer sent a malformed TC-Begin, ignoring");
            continue;
        }
        const auto component = tcap_core::decode_component(begin->components[0]);
        if (!component.has_value() || !component->invoke.has_value() ||
            !component->invoke->operation_code.local.has_value()) {
            spdlog::warn("chf: CAP peer's TC-Begin did not carry a decodable Invoke, ignoring");
            continue;
        }
        // Real, disclosed leniency, symmetric with UDM's own MAP client
        // (nfs/udm/src/map_client.cpp): logged when present, not required -- some real gsmSSF peers
        // may not negotiate a structured dialogue portion at all.
        if (begin->dialogue_portion.has_value()) {
            const auto aarq = tcap_core::decode_dialogue_portion_request(*begin->dialogue_portion);
            if (aarq.has_value()) {
                spdlog::info("chf: real CAP peer opened the dialogue with a structured AARQ "
                             "(applicationContextName has {} arcs)",
                             aarq->application_context_name.size());
            }
        }

        const auto& invoke = *component->invoke;
        if (*invoke.operation_code.local != cap_core::Opcode::kInitialDp) {
            spdlog::info("chf: CAP peer's TC-Begin carried opcode {} (only InitialDP=0 is "
                         "implemented), ignoring",
                         *invoke.operation_code.local);
            continue;
        }

        if (initial_dp_counter_ != nullptr) {
            initial_dp_counter_->Add(1);
        }

        if (calls.size() >= kMaxCalls) {
            spdlog::warn("chf: {} CAP calls are open on this association: no more", kMaxCalls);
            release_call(socket, begin->originating_transaction_id);
            continue;
        }
        const auto arg = cap_core::decode_initial_dp_arg(invoke.parameter);
        if (!arg.has_value() || !arg->imsi.has_value()) {
            spdlog::warn("chf: real InitialDP missing a decodable arg or IMSI -- real "
                         "missingParameter ReturnError");
            tcap_core::ReturnError re;
            re.invoke_id = invoke.invoke_id;
            re.error_code.local = cap_core::ErrorCode::kMissingParameter;
            tcap_core::TcEnd end;
            end.destination_transaction_id = begin->originating_transaction_id;
            end.components.push_back(tcap_core::encode_return_error(re));
            send_tcap(socket, tcap_core::encode_tc_end(end));
            continue;
        }

        const auto imsi_digits = tbcd_core::decode_tbcd(*arg->imsi);
        const std::string supi = "imsi-" + imsi_digits;
        spdlog::info(
            "chf: real CAP InitialDP received (SUPI={}, serviceKey={})", supi, arg->service_key);

        const auto ref = charging_data_store_.create(supi);
        credit_sessions_.open(ref,
                              {.node = "CAP-gsmSSF",
                               .charging_information_type = "CAP",
                               .attributes = chf::cap_attributes(arg->service_key,
                                                                 arg->called_party_number,
                                                                 arg->calling_party_number,
                                                                 supi,
                                                                 arg->parameters),
                               .sequence = 1});
        CapCall call{.ref = ref,
                     .supi = supi,
                     .rating_group = arg->service_key,
                     // ADR-0351: a renewal is rated in the scope of the InitialDP.
                     .attributes = chf::cap_attributes(arg->service_key,
                                                       arg->called_party_number,
                                                       arg->calling_party_number,
                                                       supi,
                                                       arg->parameters),
                     .peer_transaction_id = begin->originating_transaction_id};
        sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging usage{};
        usage.ratingGroup = static_cast<sbi_gen::Uint32>(arg->service_key);
        const auto charged = chf::charge_one_usage(catalog_client,
                                                   balance_client,
                                                   cdr_writer_,
                                                   rating_decision_store_,
                                                   charging_data_store_,
                                                   grant_counter_,
                                                   reserve_rejected_counter_,
                                                   ref,
                                                   "Create",
                                                   supi,
                                                   "CAP-gsmSSF",
                                                   // Real, disclosed: "CAP-gsmSSF" is this
                                                   // project's own protocol-identity label, not a
                                                   // real TS 32.298 NetworkFunctionality value, so
                                                   // encode_chf_cdr already returns an empty blob
                                                   // for this whole real call path regardless --
                                                   // recording_network_function_id has no live
                                                   // effect here, not threaded through CapServer's
                                                   // own constructor for that reason.
                                                   "",
                                                   call.sequence,
                                                   usage,
                                                   // AI quota sizing and the feature store are
                                                   // N40-only today; passed explicitly rather than
                                                   // defaulted so the attributes argument lands in
                                                   // the right position.
                                                   nullptr,
                                                   nullptr,
                                                   std::nullopt,
                                                   call.attributes,
                                                   &catalog_snapshot_,
                                                   std::nullopt,
                                                   /*used_is_interval=*/false,
                                                   /*reports_use=*/false);

        std::int32_t max_call_period_duration = 0; // 100ms units, real ApplyChargingArg field
        if (charged.reserved && charged.rating.grant.has_value() &&
            charged.rating.grant->time.has_value()) {
            max_call_period_duration = static_cast<std::int32_t>(*charged.rating.grant->time) * 10;
        }

        credit_sessions_.refresh(ref, call.sequence, max_call_period_duration / 10);

        if (max_call_period_duration <= 0) {
            spdlog::info("chf: CAP call of {} is refused: no time granted", supi);
            settle(call, 0);
            release_call(socket, call.peer_transaction_id);
            continue;
        }

        cap_core::RequestReportBcsmEventArg rrbe;
        cap_core::BcsmEvent answer_evt;
        answer_evt.event_type_bcsm = cap_core::EventTypeBcsm::kOAnswer;
        answer_evt.monitor_mode = cap_core::MonitorMode::kNotifyAndContinue;
        cap_core::BcsmEvent disconnect_evt;
        disconnect_evt.event_type_bcsm = cap_core::EventTypeBcsm::kODisconnect;
        disconnect_evt.monitor_mode = cap_core::MonitorMode::kNotifyAndContinue;
        rrbe.bcsm_events = {answer_evt, disconnect_evt};

        tcap_core::Invoke rrbe_invoke;
        rrbe_invoke.invoke_id = 2;
        rrbe_invoke.operation_code.local = cap_core::Opcode::kRequestReportBcsmEvent;
        rrbe_invoke.parameter = cap_core::encode_request_report_bcsm_event_arg(rrbe);

        cap_core::ApplyChargingArg ac;
        ac.max_call_period_duration = max_call_period_duration;
        // ADR-0985: not released when the time is over: the MSC reports, and gets more time or a
        // ReleaseCall.

        tcap_core::Invoke ac_invoke;
        ac_invoke.invoke_id = 3;
        ac_invoke.operation_code.local = cap_core::Opcode::kApplyCharging;
        ac_invoke.parameter = cap_core::encode_apply_charging_arg(ac);

        // The MSC holds the call until it hears this (TS 29.078 11.11).
        tcap_core::Invoke go_on;
        go_on.invoke_id = 4;
        go_on.operation_code.local = cap_core::Opcode::kContinue;

        // Real AARE (dialogue response), sent only when the gsmSSF peer opened with a real,
        // structured AARQ -- ACSE only expects a dialogue response when a dialogue was actually
        // proposed. Echoes back the real gsmSSF-scfGenericAC OID the peer proposed (real X.227
        // semantics: accepting the SAME application context the AARQ named, not inventing a
        // different one) with ResultType::kAccepted and a real
        // DialogServiceUserType::kNoReasonGiven diagnostic (no real reason needed for an accept).
        tcap_core::TcContinue cont;
        ++last_transaction;
        for (int shift = 24; shift >= 0; shift -= 8) {
            cont.originating_transaction_id.push_back(
                static_cast<std::uint8_t>(last_transaction >> shift));
        }
        cont.destination_transaction_id = begin->originating_transaction_id;
        if (begin->dialogue_portion.has_value()) {
            tcap_core::DialogueResponse aare;
            aare.application_context_name = cap_core::kGsmssfScfGenericAcOid;
            aare.result = tcap_core::ResultType::kAccepted;
            aare.diagnostic.is_user_type = true;
            aare.diagnostic.value = tcap_core::DialogServiceUserType::kNoReasonGiven;
            cont.dialogue_portion = tcap_core::encode_dialogue_portion_response(aare);
        }
        cont.components.push_back(tcap_core::encode_invoke(rrbe_invoke));
        cont.components.push_back(tcap_core::encode_invoke(ac_invoke));
        cont.components.push_back(tcap_core::encode_invoke(go_on));
        calls.insert_or_assign(cont.originating_transaction_id, std::move(call));

        send_tcap(socket, tcap_core::encode_tc_continue(cont));
        if (apply_charging_counter_ != nullptr) {
            apply_charging_counter_->Add(1);
        }
        spdlog::info("chf: real CAP RequestReportBCSMEvent+ApplyCharging sent "
                     "(maxCallPeriodDuration={} = {}s)",
                     max_call_period_duration,
                     max_call_period_duration / 10);
    }
}

} // namespace chf
