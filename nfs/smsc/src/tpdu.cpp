#include "tpdu.hpp"

#include "sms_core/sms.hpp"

namespace smsc {

namespace {

tl::unexpected<std::string> fail(std::string why) {
    return tl::unexpected<std::string>(std::move(why));
}

constexpr std::size_t kMaxUserDataOctets = 140; // TS 23.040 9.2.3.24

} // namespace

tl::expected<Submit, std::string> decode_submit(std::span<const std::uint8_t> tpdu) {
    if (tpdu.size() < 2) {
        return fail("SMS-SUBMIT shorter than 2 octets");
    }
    const std::uint8_t first = tpdu[0];
    if ((first & 0x03) != 0x01) {
        return fail("not an SMS-SUBMIT (TP-MTI)");
    }
    Submit s;
    s.reject_duplicates = (first & 0x04) != 0;
    s.validity_format = (first >> 3) & 0x03;
    s.status_report_request = (first & 0x20) != 0;
    s.user_data_header = (first & 0x40) != 0;
    s.reply_path = (first & 0x80) != 0;
    s.message_reference = tpdu[1];
    std::size_t pos = 2;
    std::size_t consumed = 0;
    auto da = sms_core::decode_tp_address(tpdu.subspan(pos), consumed);
    if (!da) {
        return fail("TP-DA: " + da.error());
    }
    if (da->alphanumeric()) {
        return fail("TP-DA is alphanumeric");
    }
    s.destination_digits = da->digits;
    s.destination_toa = da->type_of_address;
    pos += consumed;
    // TP-PID, TP-DCS, TP-VP (9.2.3.3: bits 4-3 = 10 relative 1 octet, 01 enhanced / 11 absolute
    // 7 octets), TP-UDL.
    const std::size_t vp_len = s.validity_format == 0 ? 0 : (s.validity_format == 0b10 ? 1 : 7);
    if (tpdu.size() < pos + 2 + vp_len + 1) {
        return fail("SMS-SUBMIT truncated before TP-UDL");
    }
    s.protocol_identifier = tpdu[pos];
    s.data_coding_scheme = tpdu[pos + 1];
    pos += 2;
    s.validity_period.assign(tpdu.begin() + static_cast<std::ptrdiff_t>(pos),
                             tpdu.begin() + static_cast<std::ptrdiff_t>(pos + vp_len));
    pos += vp_len;
    s.user_data_length = tpdu[pos];
    ++pos;
    if (tpdu.size() - pos > kMaxUserDataOctets) {
        return fail("TP-UD longer than 140 octets");
    }
    if (s.user_data_length > 0 && pos == tpdu.size()) {
        return fail("TP-UDL is not 0 but TP-UD is missing");
    }
    // TP-UD is carried to the SMS-DELIVER as received with its TP-UDL: the SC does not recode.
    s.user_data.assign(tpdu.begin() + static_cast<std::ptrdiff_t>(pos), tpdu.end());
    return s;
}

std::optional<std::chrono::seconds> relative_validity(const Submit& s) {
    if (s.validity_format != 0b10 || s.validity_period.size() != 1) {
        return std::nullopt;
    }
    using std::chrono::hours;
    using std::chrono::minutes;
    const int vp = s.validity_period[0];
    // TS 23.040 9.2.3.12.1.
    if (vp <= 143) {
        return minutes((vp + 1) * 5);
    }
    if (vp <= 167) {
        return hours(12) + minutes((vp - 143) * 30);
    }
    if (vp <= 196) {
        return hours(24 * (vp - 166));
    }
    return hours(24 * 7 * (vp - 192));
}

Bytes encode_deliver(const DeliverFields& d) {
    Bytes out;
    // TS 23.040 9.2.2.1: TP-MTI 00, TP-MMS bit 2 (1 = no more messages), TP-SRI bit 5,
    // TP-UDHI bit 6, TP-RP bit 7. TP-LP (bit 3) is not set: the SC spawns nothing.
    std::uint8_t first = 0x00;
    if (!d.more_messages_to_send) {
        first |= 0x04;
    }
    if (d.status_report_indication) {
        first |= 0x20;
    }
    if (d.user_data_header) {
        first |= 0x40;
    }
    if (d.reply_path) {
        first |= 0x80;
    }
    out.push_back(first);
    const auto oa = sms_core::encode_tp_address(d.originator_digits, d.originator_toa);
    out.insert(out.end(), oa.begin(), oa.end());
    out.push_back(d.protocol_identifier);
    out.push_back(d.data_coding_scheme);
    out.insert(out.end(), d.scts.begin(), d.scts.end());
    out.push_back(d.user_data_length);
    out.insert(out.end(), d.user_data.begin(), d.user_data.end());
    return out;
}

} // namespace smsc
