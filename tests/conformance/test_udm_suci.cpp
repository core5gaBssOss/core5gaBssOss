// ADR-1017: the UDM opens SUCIs with the keys of its settings. TS 33.501 V19.7.0 annex C.4 gives
// the two private keys and the SUCIs of an IMSI and of a NAI.

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <unistd.h>

#include "../../nfs/udm/src/af_identifiers.hpp"
#include "../../nfs/udm/src/suci.hpp"
#include "aka_crypto/hex.hpp"
#include "aka_crypto/suci.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

class UdmSuci : public ::testing::Test {
protected:
    void SetUp() override {
        dir_ = std::filesystem::temp_directory_path() / ("suci-" + std::to_string(::getpid()));
        std::filesystem::create_directories(dir_);
        std::ofstream(dir_ / "a") << kKeyA;
        std::ofstream(dir_ / "b") << kKeyB << "\n";
        std::ofstream(dir_ / "short") << "12ab";
    }
    void TearDown() override { std::filesystem::remove_all(dir_); }

    static json key(int id, const char* profile, const char* file) {
        return {{"id", id}, {"profile", profile}, {"private_key_file", file}};
    }
    udm::SuciOpener opener(const json& keys, bool null_scheme = true) const {
        return {{{"accept_null_scheme", null_scheme}, {"keys", keys}}, dir_.string()};
    }

    static constexpr const char* kKeyA =
        "c53c22208b61860b06c62e5406a7b330c2b577aa5558981510d128247d38bd1d";
    static constexpr const char* kKeyB =
        "f1ab1074477ebcc7f554ea1c5fc368b1616730155e0041ac447d6301975fecda";
    static constexpr const char* kImsiA = "b2e92f836055a255837debf850b528997ce0201cb82adfe4be1f587d"
                                          "07d8457dcb02352410cddd9e730ef3fa87";
    static constexpr const char* kImsiB =
        "039aab8376597021e855679a9778ea0b67396e68c66df32c0f41e9acca2da9b9d146a33fc2716ac7dae96aa30a"
        "4d";
    static constexpr const char* kNaiA =
        "977d8b2fdaa7b64aa700d04227d5b440630ea4ec50f9082273a26bb678c922228e358a1582adb15322c10e5151"
        "41d2039a12e1d7783a97f1ac";
    std::filesystem::path dir_;
};

// ADR-1063: each application function knows a phone by another name.
TEST(UdmAfIdentifiers, EachApplicationHasItsOwnNameForAPhone) {
    const auto dir = std::filesystem::temp_directory_path() / "udm-af-identifiers-test";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "one") << std::string(128, '1') << "\n";
    std::ofstream(dir / "two") << std::string(128, '2');
    const auto with = [&](const char* realm, const char* file) {
        return udm::AfIdentifiers({{"realm", realm}, {"key_file", file}}, dir.string());
    };
    const auto here = with("op.test", "one");
    const auto game = here.make("imsi-999700000000001", "game");
    ASSERT_TRUE(game.has_value());
    EXPECT_TRUE(std::regex_match(*game, std::regex("extid-[a-z2-7]{10,64}@op[.]test"))) << *game;
    EXPECT_EQ(with("op.test", "one").make("imsi-999700000000001", "game"), game)
        << "another UDM gives the same";
    EXPECT_NE(here.make("imsi-999700000000001", "shop"), game);
    EXPECT_NE(here.make("imsi-999700000000002", "game"), game);
    EXPECT_EQ(here.open(*game), "imsi-999700000000001");
    for (auto wrong : {std::string("extid-abc@op.test"),
                       std::string("extid-@op.test"),
                       std::string("msisdn-1"),
                       std::string("extid-") + std::string(60, 'a') + "@op.test"}) {
        EXPECT_FALSE(here.open(wrong)) << wrong;
    }
    auto changed = *game;
    changed[10] = changed[10] == 'a' ? 'b' : 'a';
    EXPECT_FALSE(here.open(changed));
    EXPECT_FALSE(with("op.test", "two").open(*game)) << "another key";
    EXPECT_FALSE(with("", "none").make("imsi-999700000000001", "game")) << "switched off";
    EXPECT_THROW(with("op.test", "none"), std::runtime_error);
    std::filesystem::remove_all(dir);
}

} // namespace

TEST_F(UdmSuci, OpensTheSucisOfTheSpecification) {
    const auto sidf = opener({key(1, "A", "a"), key(2, "B", "b")});
    const std::string start = "suci-0-274-012-678-";
    EXPECT_EQ(sidf.open(start + "1-1-" + kImsiA), "imsi-274012001002086");
    EXPECT_EQ(sidf.open(start + "2-2-" + kImsiB), "imsi-274012001002086");
    EXPECT_EQ(sidf.open(std::string("suci-1-a-realm.example.com-678-1-1-") + kNaiA),
              "nai-verylongusername1@a-realm.example.com");
}

TEST_F(UdmSuci, TakesOnlyTheKeyThatThePhoneNames) {
    const auto sidf = opener({key(1, "A", "a"), key(1, "B", "b")});
    const std::string start = "suci-0-274-012-678-";
    EXPECT_TRUE(sidf.open(start + "2-1-" + kImsiB));
    EXPECT_FALSE(sidf.open(start + "1-2-" + kImsiA));
    EXPECT_FALSE(sidf.open(start + "2-1-" + kImsiA));
    auto changed = std::string(kImsiA);
    changed.back() = '8';
    EXPECT_FALSE(sidf.open(start + "1-1-" + changed));
    for (const char* rest : {"1-1-", "1-1-00", "1-1-xy", "3-1-00", "1-999-00", "1-1"}) {
        EXPECT_FALSE(sidf.open(start + rest)) << rest;
    }
}

TEST_F(UdmSuci, TheNullSchemeOnlyWhenItIsAccepted) {
    const std::string imsi = "suci-0-999-70-0-0-0-0000000001", nai = "suci-1-example.com-0-0-0-";
    EXPECT_EQ(opener(json::array()).open(imsi), "imsi-999700000000001");
    EXPECT_EQ(opener(json::array()).open(nai), "nai-@example.com");
    EXPECT_FALSE(opener(json::array(), false).open(imsi));
    EXPECT_FALSE(opener(json::array(), false).open(nai));
    EXPECT_EQ(opener(json::array(), false).open("imsi-999700000000001"), "imsi-999700000000001");
}

TEST_F(UdmSuci, AKeyThatCannotBeUsedStopsTheStart) {
    EXPECT_THROW(opener(json::array({key(1, "A", "none")})), std::runtime_error);
    EXPECT_THROW(opener(json::array({key(1, "A", "short")})), std::runtime_error);
    EXPECT_THROW(opener(json::array({key(256, "A", "a")})), std::runtime_error);
    EXPECT_THROW(opener(json::array({key(1, "C", "a")})), std::runtime_error);
    EXPECT_THROW(opener(json::array({key(1, "A", "a"), key(1, "A", "b")})), std::runtime_error);
}

// What the test phones send: the public keys are those of annex C.4.
TEST_F(UdmSuci, OpensWhatAPhoneConceals) {
    const std::vector<std::uint8_t> msin{0x00, 0x01, 0x20, 0x80, 0xf6};
    const auto pub_a =
        *aka_crypto::from_hex("5a8d38864820197c3394b92613b20b91633cbd897119273bf8e4a6f4eec0a650");
    const auto pub_b =
        *aka_crypto::from_hex("0272da71976234ce833a6907425867b82e074d44ef907dfb4b3e21c1c2256ebcd1");
    const auto a = aka_crypto::conceal_profile_a(msin, pub_a);
    const auto again = aka_crypto::conceal_profile_a(msin, pub_a);
    const auto b = aka_crypto::conceal_profile_b(msin, pub_b);
    ASSERT_TRUE(a && again && b);
    EXPECT_NE(*a, *again); // nobody can tell that it is the same phone
    const auto sidf = opener(json::array({key(1, "A", "a"), key(2, "B", "b")}));
    const std::string start = "suci-0-274-012-678-";
    EXPECT_EQ(sidf.open(start + "1-1-" + aka_crypto::to_hex(*a)), "imsi-274012001002086");
    EXPECT_EQ(sidf.open(start + "2-2-" + aka_crypto::to_hex(*b)), "imsi-274012001002086");
}
