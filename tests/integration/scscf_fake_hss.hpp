#pragma once

// The HSS the S-CSCF's unit tests script.

#include <cstdint>
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "hss_client.hpp"
#include "scscf_test_ue.hpp"

namespace scscf_test {

inline const std::string kTel = "tel:+999700000000101";
inline const std::string kBarred = "sip:hidden@" + kDomain;

class FakeHss : public scscf::Hss {
public:
    tl::expected<scscf::AuthVector, scscf::HssError>
    auth_vector(const std::string&, const std::optional<scscf::Resynchronisation>& r) override {
        resync = r;
        ++vectors;
        if (error) {
            return tl::unexpected(*error);
        }
        return vector();
    }
    tl::expected<void, scscf::HssError>
    assign(const std::string&, const std::string& impu, scscf::Assignment assignment) override {
        assignments.emplace_back(impu, assignment);
        if (error) {
            return tl::unexpected(*error);
        }
        return {};
    }
    tl::expected<scscf::Profile, scscf::HssError> profile(const std::string&) override {
        if (profile_error) {
            return tl::unexpected(*profile_error);
        }
        return data;
    }
    // A different vector each time, as from a real HSS.
    scscf::AuthVector vector() const {
        scscf::AuthVector v;
        const auto base = static_cast<std::uint8_t>(vectors * 16);
        std::iota(v.rand.begin(), v.rand.end(), base);
        std::iota(v.autn.begin(), v.autn.end(), static_cast<std::uint8_t>(base + 1));
        std::iota(v.ck.begin(), v.ck.end(), static_cast<std::uint8_t>(base + 2));
        std::iota(v.ik.begin(), v.ik.end(), static_cast<std::uint8_t>(base + 3));
        v.xres = {1, 0, 3, 4, 5, 6, 7, static_cast<std::uint8_t>(vectors)};
        return v;
    }

    std::optional<scscf::HssError> error;
    std::optional<scscf::HssError> profile_error;
    std::optional<scscf::Resynchronisation> resync;
    std::vector<std::pair<std::string, scscf::Assignment>> assignments;
    scscf::Profile data{.identities = {{.uri = kBarred, .display_name = "", .barred = true},
                                       {.uri = kImpu, .display_name = "Alice", .barred = false},
                                       {.uri = kTel, .display_name = "", .barred = false}},
                        .ecf = "ecf.test",
                        .ccf = "ccf.test"};
    int vectors = 0;
};

} // namespace scscf_test
