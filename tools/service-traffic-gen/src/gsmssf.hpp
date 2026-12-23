#pragma once

// A gsmSSF (the MSC side of a 2G/3G call) towards the CHF's gsmSCF: CAP over TCAP, SCCP, M3UA and
// SCTP. One association, one call at a time: the CHF keeps one open call per association
// (nfs/chf/src/cap_server.cpp). Also the CHF tests' 2G/3G client.

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cap_core/cap_dictionary.hpp"
#include "cap_core/cap_operations.hpp"
#include "ss7_core/m3ua_asp.hpp"
#include "ss7_core/m3ua_dictionary.hpp"
#include "ss7_core/m3ua_header.hpp"
#include "ss7_core/m3ua_protocol_data.hpp"
#include "ss7_core/m3ua_tlv.hpp"
#include "ss7_core/sccp_dictionary.hpp"
#include "ss7_core/sccp_udt.hpp"
#include "ss7_core/sctp_socket.hpp"
#include "tbcd_core/tbcd.hpp"
#include "tcap_core/component.hpp"
#include "tcap_core/dialogue_portion.hpp"
#include "tcap_core/message.hpp"

namespace service_traffic {

class GsmSsf {
public:
    // Opens the association and activates the ASP. False when the CHF does not answer.
    bool connect(const std::string& address = "127.0.0.1",
                 std::uint16_t port = ss7_core::dictionary::kSctpPort,
                 std::chrono::milliseconds answer_within = std::chrono::seconds(30)) {
        namespace dict = ss7_core::dictionary;
        socket_.connect(address, port);
        socket_.set_receive_timeout(answer_within);
        send_m3ua(dict::MessageClass::kAspsm,
                  dict::AspsmMessageType::kAspUp,
                  ss7_core::encode_asp_state_message(dict::AspsmMessageType::kAspUp, {}));
        if (socket_.receive().empty()) {
            return false;
        }
        ss7_core::AspTrafficMessage active;
        active.traffic_mode_type = dict::TrafficModeType::kOverride;
        send_m3ua(dict::MessageClass::kAsptm,
                  dict::AsptmMessageType::kAspActive,
                  ss7_core::encode_asp_traffic_message(dict::AsptmMessageType::kAspActive, active));
        return !socket_.receive().empty();
    }

    void send_initial_dp(std::int32_t service_key, const std::string& imsi_digits) {
        cap_core::InitialDpArg idp;
        idp.service_key = service_key;
        idp.called_party_number = {0x00, 0x11, 0x22};
        idp.calling_party_number = std::vector<std::uint8_t>{0x00, 0x33, 0x44};
        idp.event_type_bcsm = 12; // collectedInfo
        idp.imsi = tbcd_core::encode_tbcd(imsi_digits);

        tcap_core::Invoke invoke;
        invoke.invoke_id = 1;
        invoke.operation_code.local = cap_core::Opcode::kInitialDp;
        invoke.parameter = cap_core::encode_initial_dp_arg(idp);

        tcap_core::DialogueRequest aarq;
        aarq.application_context_name = cap_core::kGsmssfScfGenericAcOid;
        tcap_core::TcBegin begin;
        begin.originating_transaction_id = kTransaction;
        begin.dialogue_portion = tcap_core::encode_dialogue_portion_request(aarq);
        begin.components.push_back(tcap_core::encode_invoke(invoke));
        send_tcap(tcap_core::encode_tc_begin(begin));
    }

    // The last ApplyChargingReport: the call has ended after `seconds`.
    void send_final_report(std::int32_t seconds) { send_report(seconds, false); }

    // An ApplyChargingReport; `active`: the granted period is over and the call goes on.
    void send_report(std::int32_t seconds, bool active) {
        cap_core::ApplyChargingReportArg report;
        report.elapsed_hundred_ms_units = seconds * 10;
        report.leg_active = active;

        tcap_core::Invoke invoke;
        invoke.invoke_id = 1; // free again: the InitialDP is answered
        invoke.operation_code.local = cap_core::Opcode::kApplyChargingReport;
        invoke.parameter = cap_core::encode_apply_charging_report_arg(report);

        tcap_core::TcContinue cont;
        cont.originating_transaction_id = kTransaction;
        cont.destination_transaction_id = {0x00, 0x00, 0x00, 0x01};
        cont.components.push_back(tcap_core::encode_invoke(invoke));
        send_tcap(tcap_core::encode_tc_continue(cont));
    }

    // Waits for the CHF's next message; false when the association closed.
    bool receive() { return !socket_.receive().empty(); }

    struct Reply {
        bool ended = false;                    // TC-End
        std::optional<std::int32_t> granted_s; // ApplyCharging's maxCallPeriodDuration
    };
    // The CHF's next TCAP message, decoded. nullopt when the association closed or the message is
    // none; throws std::runtime_error when nothing comes in time.
    std::optional<Reply> reply() {
        namespace dict = ss7_core::dictionary;
        const auto bytes = socket_.receive();
        std::size_t offset = 0;
        std::uint32_t length = 0;
        if (bytes.empty() || !ss7_core::decode_m3ua_header(bytes, offset, length)) {
            return std::nullopt;
        }
        const std::vector<std::uint8_t> body(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                             bytes.end());
        const auto tlvs = ss7_core::decode_m3ua_tlvs(body);
        const auto* data =
            tlvs ? ss7_core::find_m3ua_tlv(*tlvs, dict::ParamTag::kProtocolData) : nullptr;
        const auto pd =
            data != nullptr ? ss7_core::decode_m3ua_protocol_data(data->value) : std::nullopt;
        const auto udt = pd ? ss7_core::decode_sccp_udt(pd->user_protocol_data) : std::nullopt;
        if (!udt) {
            return std::nullopt;
        }
        Reply out;
        if (tcap_core::peek_tc_message_tag(udt->data) == tcap_core::MessageTag::kEnd) {
            out.ended = true;
            return out;
        }
        const auto cont = tcap_core::decode_tc_continue(udt->data);
        if (!cont) {
            return std::nullopt;
        }
        for (const auto& tlv : cont->components) {
            const auto component = tcap_core::decode_component(tlv);
            if (component && component->invoke &&
                component->invoke->operation_code.local == cap_core::Opcode::kApplyCharging) {
                if (const auto arg =
                        cap_core::decode_apply_charging_arg(component->invoke->parameter)) {
                    out.granted_s = arg->max_call_period_duration / 10;
                }
            }
        }
        return out;
    }

private:
    void send_m3ua(std::uint8_t cls, std::uint8_t type, const std::vector<std::uint8_t>& body) {
        auto msg =
            ss7_core::encode_m3ua_header({cls, type}, static_cast<std::uint32_t>(body.size()));
        msg.insert(msg.end(), body.begin(), body.end());
        socket_.send(msg);
    }

    void send_tcap(const std::vector<std::uint8_t>& tcap) {
        namespace dict = ss7_core::dictionary;
        ss7_core::SccpUdt udt;
        udt.protocol_class = dict::ProtocolClass::kClass0;
        udt.called_party.ssn_present = true;
        udt.called_party.ssn = dict::SubsystemNumber::kHlr;
        udt.calling_party.ssn_present = true;
        udt.calling_party.ssn = dict::SubsystemNumber::kMsc;
        udt.data = tcap;

        ss7_core::M3uaProtocolData pd;
        pd.opc = 1;
        pd.dpc = 2;
        pd.si = dict::ServiceIndicator::kSccp;
        pd.ni = 2;
        pd.sls = 0;
        pd.user_protocol_data = ss7_core::encode_sccp_udt(udt);
        ss7_core::M3uaTlv tlv;
        tlv.tag = dict::ParamTag::kProtocolData;
        tlv.value = ss7_core::encode_m3ua_protocol_data(pd);
        std::vector<std::uint8_t> body;
        ss7_core::encode_m3ua_tlv(body, tlv);
        send_m3ua(dict::MessageClass::kTransfer, dict::TransferMessageType::kData, body);
    }

    const std::vector<std::uint8_t> kTransaction{0x00, 0x00, 0x04, 0x02};
    ss7_core::SctpSocket socket_;
};

} // namespace service_traffic
