#include "gtpv2c_core/mm_context.hpp"

#include <algorithm>
#include <cstddef>

namespace gtpv2c {

namespace {

constexpr std::uint8_t kSecurityMode = 4; // table 8.38-1
constexpr std::uint8_t kNhi = 0x10, kDrxi = 0x08, kUambri = 0x02, kOsci = 0x01, kSambri = 0x80;
constexpr std::uint8_t kNrna = 0x04; // Extended Access Restriction Data

void put_count(Bytes& out, std::uint32_t count) {
    out.push_back(static_cast<std::uint8_t>(count >> 16));
    out.push_back(static_cast<std::uint8_t>(count >> 8));
    out.push_back(static_cast<std::uint8_t>(count));
}
void put_field(Bytes& out, const Bytes& field) { // with one octet of length
    const auto size = std::min<std::size_t>(field.size(), 255);
    out.push_back(static_cast<std::uint8_t>(size));
    out.insert(out.end(), field.begin(), field.begin() + static_cast<std::ptrdiff_t>(size));
}

// Reads front to back. After a read past the end nothing succeeds any more.
class Reader {
public:
    explicit Reader(const Bytes& in) : in_(in) {}
    bool ok() const { return ok_; }
    bool at_end() const { return at_ == in_.size(); }
    std::uint8_t octet() {
        if (!need(1)) {
            return 0;
        }
        return in_[at_++];
    }
    Bytes octets(std::size_t n) {
        if (!need(n)) {
            return {};
        }
        Bytes out(in_.begin() + static_cast<std::ptrdiff_t>(at_),
                  in_.begin() + static_cast<std::ptrdiff_t>(at_ + n));
        at_ += n;
        return out;
    }
    Bytes field() { return octets(octet()); }
    std::uint32_t count() {
        const std::uint32_t a = octet(), b = octet(), c = octet();
        return a << 16 | b << 8 | c;
    }
    std::array<std::uint8_t, 32> key() {
        std::array<std::uint8_t, 32> out{};
        const auto got = octets(out.size());
        std::copy(got.begin(), got.end(), out.begin());
        return out;
    }

private:
    bool need(std::size_t n) {
        ok_ = ok_ && in_.size() - at_ >= n;
        return ok_;
    }
    const Bytes& in_;
    std::size_t at_ = 0;
    bool ok_ = true;
};

Bytes tbcd(const std::string& digits) {
    Bytes out;
    for (std::size_t i = 0; i < digits.size(); i += 2) {
        const int high = i + 1 < digits.size() ? digits[i + 1] - '0' : 0x0F;
        out.push_back(static_cast<std::uint8_t>(high << 4 | (digits[i] - '0')));
    }
    return out;
}
std::string digits_of(const Bytes& tbcd) {
    std::string out;
    for (const auto octet : tbcd) {
        for (const int digit : {octet & 0x0F, octet >> 4}) {
            if (digit <= 9) {
                out.push_back(static_cast<char>('0' + digit));
            }
        }
    }
    return out;
}

} // namespace

Bytes encode_mm_context(const EpsMmContext& c) {
    Bytes out;
    out.push_back(static_cast<std::uint8_t>(kSecurityMode << 5 |
                                            (c.next_hop.has_value() ? kNhi : 0) | (c.ksi & 7)));
    out.push_back(0); // no authentication vectors, no used AMBR, no old security context
    out.push_back(static_cast<std::uint8_t>((c.integrity & 7) << 4 | (c.ciphering & 0x0F)));
    put_count(out, c.downlink_count);
    put_count(out, c.uplink_count);
    out.insert(out.end(), c.kasme.begin(), c.kasme.end());
    if (c.next_hop.has_value()) {
        out.insert(out.end(), c.next_hop->nh.begin(), c.next_hop->nh.end());
        out.push_back(c.next_hop->ncc & 7);
    }
    put_field(out, c.ue_network_capability);
    put_field(out, {}); // MS network capability
    put_field(out, tbcd(c.mei));
    out.push_back(0);              // access restrictions to other radio networks
    put_field(out, {});            // voice domain preference
    out.insert(out.end(), {0, 0}); // UE radio capability for paging
    put_field(out, c.nr_in_5gs_not_allowed ? Bytes{kNrna} : Bytes{});
    put_field(out, {}); // UE additional security capability
    put_field(out, c.ue_nr_security_capability);
    out.insert(out.end(), {0, 0}); // APN rate control statuses
    put_field(out, {});            // core network restrictions
    put_field(out, {});            // UE radio capability ID
    out.push_back(static_cast<std::uint8_t>(c.type));
    return out;
}

std::optional<EpsMmContext> decode_mm_context(const Bytes& value) {
    Reader in(value);
    EpsMmContext c;
    const auto first = in.octet();
    const auto second = in.octet();
    const auto third = in.octet();
    if (!in.ok() || first >> 5 != kSecurityMode) {
        return std::nullopt;
    }
    c.ksi = first & 7;
    c.integrity = third >> 4 & 7;
    c.ciphering = third & 0x0F;
    c.downlink_count = in.count();
    c.uplink_count = in.count();
    c.kasme = in.key();
    for (int i = 0; i < (second >> 2 & 7); ++i) { // figure 8.38-9: RAND, XRES, AUTN, KASME
        in.octets(16);
        in.field();
        in.field();
        in.octets(32);
    }
    for (int i = 0; i < second >> 5; ++i) { // figure 8.38-8: RAND, XRES, CK, IK, AUTN
        in.octets(16);
        in.field();
        in.octets(32);
        in.field();
    }
    if ((first & kDrxi) != 0) {
        in.octets(2);
    }
    if ((first & kNhi) != 0) {
        NextHop next;
        next.nh = in.key();
        next.ncc = in.octet() & 7;
        c.next_hop = next;
    }
    in.octets((third & kSambri) != 0 ? 8 : 0);
    in.octets((second & kUambri) != 0 ? 8 : 0);
    c.ue_network_capability = in.field();
    in.field(); // MS network capability
    c.mei = digits_of(in.field());
    in.octet(); // access restrictions to other radio networks
    if (!in.ok()) {
        return std::nullopt;
    }
    if ((second & kOsci) != 0) {
        const auto old = in.octet();
        in.octets(32);
        in.octets((old & 0x80) != 0 ? 32 : 0);
    }
    if (in.at_end()) {
        return in.ok() ? std::optional(c) : std::nullopt;
    }
    in.field(); // voice domain preference
    if (!in.at_end()) {
        const std::size_t high = in.octet();
        const std::size_t low = in.octet();
        in.octets(high << 8 | low); // UE radio capability for paging
    }
    if (!in.at_end()) {
        const auto restrictions = in.field();
        c.nr_in_5gs_not_allowed = !restrictions.empty() && (restrictions[0] & kNrna) != 0;
    }
    if (!in.at_end()) {
        in.field(); // UE additional security capability
    }
    if (!in.at_end()) {
        c.ue_nr_security_capability = in.field();
    }
    if (!in.at_end()) {
        const std::size_t high = in.octet();
        const std::size_t low = in.octet();
        in.octets(high << 8 | low); // APN rate control statuses
    }
    for (int i = 0; i < 2 && !in.at_end(); ++i) {
        in.field(); // core network restrictions, UE radio capability ID
    }
    if (!in.at_end()) {
        const auto type = in.octet() & 3;
        c.type =
            type == 3 ? SecurityContextType::NotReported : static_cast<SecurityContextType>(type);
    }
    return in.ok() ? std::optional(c) : std::nullopt;
}

} // namespace gtpv2c
