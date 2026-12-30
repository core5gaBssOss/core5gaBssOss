// ADR-1018: K and OPc of the SIMs are encrypted at rest (TS 33.117 4.2.3.2.3).

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unistd.h>

#include "../../nfs/udr/src/sim_keys.hpp"

#include <gtest/gtest.h>

namespace {

using nlohmann::json;

const std::string kFirst(64, '1');
const std::string kSecond(64, '2');

aka_crypto::KeyRing ring_of(const std::string& text) {
    const auto path =
        std::filesystem::temp_directory_path() / ("sim-keys-" + std::to_string(::getpid()));
    std::ofstream(path) << text;
    struct Remove {
        std::filesystem::path path;
        ~Remove() { std::filesystem::remove(path); }
    } const remove{path};
    return aka_crypto::KeyRing::from_file(path.string());
}

const json kAuth{{"authenticationMethod", "5G_AKA"},
                 {"encPermanentKey", "465b5ce8b199b49faa5f0a2ee238a6bc"},
                 {"encOpcKey", "cd63cb71954a9f4e48a5994e37a02baf"},
                 {"sequenceNumber", {{"sqn", "00000000002a"}}}};

} // namespace

TEST(SimKeys, AreNotReadableWhereTheyAreStored) {
    const auto ring = ring_of("a " + kFirst + "\n");
    const udr::SimKeys keys(ring);
    const auto stored = keys.at_rest("imsi-1", kAuth);
    EXPECT_EQ(stored.dump().find("465b5ce8"), std::string::npos);
    EXPECT_EQ(stored.dump().find("cd63cb71"), std::string::npos);
    EXPECT_EQ(stored["protectionParameterId"], "a");
    EXPECT_EQ(stored["sequenceNumber"], kAuth["sequenceNumber"]);
    const auto k = stored["encPermanentKey"].get<std::string>();
    EXPECT_EQ(ring.open("a", k, "imsi-1/encPermanentKey"),
              kAuth["encPermanentKey"].get<std::string>());
    // Not of another customer, not as another value, not with another key.
    EXPECT_FALSE(ring.open("a", k, "imsi-2/encPermanentKey"));
    EXPECT_FALSE(ring.open("a", k, "imsi-1/encOpcKey"));
    EXPECT_FALSE(ring.open("b", k, "imsi-1/encPermanentKey"));
    EXPECT_FALSE(ring_of("a " + kSecond).open("a", k, "imsi-1/encPermanentKey"));
    // Twice the same document: nothing changes. Two customers with one K: nobody can see it.
    EXPECT_EQ(keys.at_rest("imsi-1", stored), stored);
    EXPECT_NE(keys.at_rest("imsi-2", kAuth)["encPermanentKey"], stored["encPermanentKey"]);
}

TEST(SimKeys, ANewKeyTakesOverFromTheOldOne) {
    const auto old = udr::SimKeys(ring_of("a " + kFirst)).at_rest("imsi-1", kAuth);
    const auto both = ring_of("b " + kSecond + "\na " + kFirst + "\n");
    const auto now = udr::SimKeys(both).at_rest("imsi-1", old);
    EXPECT_EQ(now["protectionParameterId"], "b");
    EXPECT_EQ(both.open("b", now["encOpcKey"].get<std::string>(), "imsi-1/encOpcKey"),
              kAuth["encOpcKey"].get<std::string>());
    // Without the old key it is not lost by writing over it.
    EXPECT_THROW(udr::SimKeys(ring_of("b " + kSecond)).at_rest("imsi-1", old), std::runtime_error);
}

TEST(SimKeys, WithoutAKeyFileOrWithoutKeysNothingChanges) {
    EXPECT_EQ(udr::SimKeys(std::nullopt).at_rest("imsi-1", kAuth), kAuth);
    const json aaa{{"authenticationMethod", "EAP_TLS"}};
    EXPECT_EQ(udr::SimKeys(ring_of("a " + kFirst)).at_rest("imsi-1", aaa), aaa);
}

TEST(SimKeys, AKeyFileThatCannotBeUsedStopsTheStart) {
    for (const std::string& text : {std::string{},
                                    std::string{"a"},
                                    "a " + kFirst.substr(2),
                                    "a " + kFirst + " more",
                                    "a " + kFirst + "\na " + kSecond}) {
        EXPECT_THROW(ring_of(text), std::runtime_error) << text;
    }
    EXPECT_THROW(aka_crypto::KeyRing::from_file("/nowhere"), std::runtime_error);
}
