#pragma once

// ADR-0525: UE IPv4 address allocation (TS 23.501 5.8.2.2.1, "UE IP address allocation by the
// SMF"), one operator-configured pool per DNN (config/smf.json `ue_ipv4_pools`, CIDR strings).
// The lowest free host address is handed out; the network and broadcast addresses never are.
// Released at PDU session release (TS 23.502 4.3.4.2 step 2). In memory; after a restart the SM
// contexts say which are in use (ADR-0873).
//
// ADR-0655: IPv6, TS 23.501 V19.8.0 5.8.2.2.1: "if IPv6 PDU Session type is selected, an IPv6
// prefix is allocated", a /64 (item b). One optional operator-configured prefix per DNN
// (config/smf.json `ue_ipv6_prefix_pools`, "prefix/len", len 16..64) is cut into /64s, the lowest
// free one handed out. 5.8.2.2.3: the SMF also gives the UE "an interface identifier" for its link
// local address; here it is the /64's index in the pool plus one, so it is never zero.

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>

namespace smf {

class UeIpPool {
public:
    // `pools`: DNN -> "a.b.c.d/len" (len 8..30). Throws std::invalid_argument on a malformed entry
    // (a configuration error, reported at startup).
    explicit UeIpPool(const std::map<std::string, std::string>& pools,
                      const std::map<std::string, std::string>& ipv6_prefix_pools = {});

    // Whether the DNN has an IPv4 pool / an IPv6 prefix pool (the "DNN configuration" TS 23.501
    // 5.8.2.2.1 selects the PDU session type on).
    bool has_ipv4(const std::string& dnn) const;
    bool has_ipv6(const std::string& dnn) const;

    struct Ipv6Lease {
        std::array<std::uint8_t, 16> prefix{}; // the /64, low 8 octets zero
        std::array<std::uint8_t, 8> interface_id{};
    };
    // A free /64 of the DNN's prefix pool; std::nullopt when there is none or it is exhausted.
    std::optional<Ipv6Lease> allocate_ipv6(const std::string& dnn);
    void release_ipv6(const std::string& dnn, const std::array<std::uint8_t, 16>& prefix);
    // "2001:db8:0:5::/64" (TS 29.571 Ipv6Prefix), and back.
    static std::string ipv6_prefix_to_string(const std::array<std::uint8_t, 16>& prefix);
    static std::optional<std::array<std::uint8_t, 16>> parse_ipv6_prefix(const std::string& text);

    // A free address of the DNN's pool; std::nullopt when the DNN has no pool or it is exhausted.
    std::optional<std::array<std::uint8_t, 4>> allocate(const std::string& dnn);
    void release(const std::string& dnn, std::array<std::uint8_t, 4> address);

    // ADR-0873: the address of a session that was there before this start.
    void reserve(const std::string& dnn, std::array<std::uint8_t, 4> address);
    void reserve_ipv6(const std::string& dnn, const std::array<std::uint8_t, 16>& prefix);

    static std::string to_string(std::array<std::uint8_t, 4> address);
    static std::optional<std::array<std::uint8_t, 4>> parse(const std::string& dotted);

private:
    struct Pool {
        std::uint32_t first = 0; // first host address
        std::uint32_t last = 0;  // last host address
        std::set<std::uint32_t> in_use;
    };
    struct Pool6 {
        std::uint64_t network = 0;      // the high 64 bits of the configured prefix
        std::uint64_t count = 0;        // number of /64s in it
        std::set<std::uint64_t> in_use; // indices
    };
    mutable std::mutex mutex_;
    std::map<std::string, Pool> pools_;
    std::map<std::string, Pool6> pools6_;
};

} // namespace smf
