#include "av.hpp"

#include <algorithm>

#include "aka_crypto/hex.hpp"
#include "aka_crypto/kdf.hpp"

namespace hss {

namespace {

// AUTN = SQN xor AK || AMF || MAC-A (TS 33.102 6.3.2).
std::array<std::uint8_t, 16>
make_autn(const AvMaterial& m, const aka_crypto::Key128& rand, const aka_crypto::Sqn& sqn_xor_ak) {
    const auto mac_a = aka_crypto::f1(m.opc, m.k, rand, m.sqn, m.amf);
    std::array<std::uint8_t, 16> autn{};
    std::copy(sqn_xor_ak.begin(), sqn_xor_ak.end(), autn.begin());
    std::copy(m.amf.begin(), m.amf.end(), autn.begin() + 6);
    std::copy(mac_a.begin(), mac_a.end(), autn.begin() + 8);
    return autn;
}

} // namespace

sbi_gen::AvGenerationResponse generate_av(const AvMaterial& m,
                                          AvKind kind,
                                          const std::string& serving_network_name,
                                          const aka_crypto::Key128& rand) {
    const auto out = aka_crypto::f2345(m.opc, m.k, rand);
    const auto sqn_xor_ak = aka_crypto::sqn_xor_ak(m.sqn, out.ak);
    const auto autn = make_autn(m, rand, sqn_xor_ak);

    sbi_gen::AvGenerationResponse resp{};
    if (kind == AvKind::EapAkaPrime) {
        const auto [ck_prime, ik_prime] =
            aka_crypto::derive_ck_ik_prime(out.ck, out.ik, serving_network_name, sqn_xor_ak);
        sbi_gen::AvEapAkaPrime av{};
        av.avType.value = sbi_gen::AvType::EAP_AKA_PRIME;
        av.rand = aka_crypto::to_hex(rand);
        av.xres = aka_crypto::to_hex(out.res);
        av.autn = aka_crypto::to_hex(autn);
        av.ckPrime = aka_crypto::to_hex(ck_prime);
        av.ikPrime = aka_crypto::to_hex(ik_prime);
        resp.avEapAkaPrime = av;
    } else {
        const auto xres_star =
            aka_crypto::derive_res_star(out.ck, out.ik, serving_network_name, rand, out.res);
        const auto kausf =
            aka_crypto::derive_kausf(out.ck, out.ik, serving_network_name, sqn_xor_ak);
        sbi_gen::Av5GHeAka av{};
        av.avType.value = sbi_gen::AvType::V5G_HE_AKA;
        av.rand = aka_crypto::to_hex(rand);
        av.xresStar = aka_crypto::to_hex(xres_star);
        av.autn = aka_crypto::to_hex(autn);
        av.kausf = aka_crypto::to_hex(kausf);
        resp.av5GHeAka = av;
    }
    return resp;
}

nlohmann::json generate_ims_aka_av(const AvMaterial& m, const aka_crypto::Key128& rand) {
    const auto out = aka_crypto::f2345(m.opc, m.k, rand);
    const auto autn = make_autn(m, rand, aka_crypto::sqn_xor_ak(m.sqn, out.ak));
    return {{"rand", aka_crypto::to_hex(rand)},
            {"xres", aka_crypto::to_hex(out.res)},
            {"autn", aka_crypto::to_hex(autn)},
            {"ck", aka_crypto::to_hex(out.ck)},
            {"ik", aka_crypto::to_hex(out.ik)}};
}

} // namespace hss
