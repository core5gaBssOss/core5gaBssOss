#include "ways.hpp"

namespace ipsmgw {

std::optional<Order> parse_order(const std::string& text) {
    return text == "IMS_FIRST"    ? std::optional(Order::ImsFirst)
           : text == "SMSF_FIRST" ? std::optional(Order::SmsfFirst)
           : text == "IMS_ONLY"   ? std::optional(Order::ImsOnly)
                                  : std::nullopt;
}

sms_routing::Outcome deliver(Order order, const Ways& ways, const sms_core::CpMessage& from) {
    sms_routing::Outcome out =
        tl::unexpected(sms_routing::NotDelivered{404, "ROUTING_INFO_NOT_FOUND"});
    bool go_on = true;
    const auto ims = [&] {
        if (!go_on || !ways.ims) {
            return;
        }
        if (const auto report = ways.ims()) {
            // The report goes back in the SMS-GMSC's own transaction.
            out = sms_core::encode_cp(
                sms_core::make_cp_data_reply(from, sms_core::encode_rp(*report)));
            go_on = false;
        } else {
            go_on = report.error() != SipFailure::NoReport;
            out = tl::unexpected(report.error() == SipFailure::Busy
                                     ? sms_routing::NotDelivered{503, "NF_CONGESTION"}
                                     : sms_routing::NotDelivered{504, ""});
        }
    };
    const auto smsf = [&] {
        if (go_on && ways.smsf && order != Order::ImsOnly) {
            out = ways.smsf();
            // 504: the SMSF or the phone did not answer in time.
            go_on = !out && out.error().status != 504;
        }
    };
    if (order == Order::SmsfFirst) {
        smsf();
        ims();
    } else {
        ims();
        smsf();
    }
    return out;
}

} // namespace ipsmgw
