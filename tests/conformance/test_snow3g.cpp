// SNOW 3G, 128-NEA1 and 128-NIA1 (ADR-0864) against published test data only.
//
// 128-NIA1: the seven sets of TS 33.401 V19.2.0 Annex C.4 (128-EIA1), which TS 33.501 Annex D.4.3
// says apply unchanged. 128-NEA1: TS 33.501 Annex D.4.2 points to the UEA2 test data of TS 35.217,
// which 3GPP does not print; the sets here, and the keystream words, are the ones in free5GC's
// tests (github.com/free5gc/nas, internal/algo/nea_test.go and snow3g/snow3g_test.go at commit
// ff5ea67383b7b5841247aab712889890b4c67d55, Apache-2.0).
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "aka_crypto/kdf.hpp"
#include "aka_crypto/nas_security.hpp"
#include "aka_crypto/snow3g.hpp"

#include <gtest/gtest.h>

namespace {

std::vector<std::uint8_t> bytes(const std::string& hex) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i, 2), nullptr, 16)));
    }
    return out;
}

template <class Key> Key key_of(const std::string& hex, std::uint8_t algorithm) {
    Key key{};
    const auto b = bytes(hex);
    std::copy(b.begin(), b.end(), key.begin());
    key.algorithm = algorithm;
    return key;
}

struct CipherSet {
    std::uint32_t count;
    std::uint8_t bearer;
    std::uint8_t direction;
    std::size_t bits;
    const char* key;
    const char* plain;
    const char* ciphered;
};

const std::vector<CipherSet>& cipher_sets() {
    // clang-format off
    static const std::vector<CipherSet> sets{
        {0x72a4f20f, 0x0c, 1, 798,
         "2bd6459f82c5b300952c49104881ff48",
         "7ec61272743bf1614726446a6c38ced166f6ca76eb5430044286346cef130f92922b03450d3a9975"
         "e5bd2ea0eb55ad8e1b199e3ec4316020e9a1b285e762795359b7bdfd39bef4b2484583d5afe082ae"
         "e638bf5fd5a606193901a08f4ab41aab9b134880",
         "8ceba62943dced3a0990b06ea1b0a2c4fb3cedc71b369f42ba64c1eb6665e72aa1c9bb0deaa20fe8"
         "6058b8baee2c2e7f0becce48b52932a53c9d5f931a3a7c532259af4325e2a65e3084ad5f6a513b7b"
         "ddc1b65f0aa0d97a053db55a88c4c4f9605e4140"},
        {0xe28bcf7b, 0x18, 0, 510,
         "efa8b2229e720c2a7c36ea55e9605695",
         "10111231e060253a43fd3f57e37607ab2827b599b6b1bbda37a8abcc5a8c550d1bfb2f494624fb50"
         "367fa36ce3bc68f11cf93b1510376b02130f812a9fa169d8",
         "e0da15ca8e2554f5e56c9468dc6c7c129c568aa5032317e04e0729646cabefa689864c410f24f919"
         "e61e3dfdfad77e560db0a9cd36c34ae4181490b29f5fa2fc"},
        {0xfa556b26, 0x03, 1, 120,
         "5acb1d644c0d51204ea5f1451010d852",
         "ad9c441f890b38c457a49d421407e800",
         "ba0f31300334c56b52a7497cbac04600"},
        {0x398a59b4, 0x05, 1, 253,
         "d3c5d592327fb11c4035c6680af8c6d1",
         "981ba6824c1bfb1ab485472029b71d808ce33e2cc3c0b5fc1f3de8a6dc66b1f0",
         "989b719cdc33ceb7cf276a52827cef94a56c40c0ab9d81f7a2a9bac60e11c4b0"},
        {0x72a4f20f, 0x09, 0, 837,
         "6090eae04c83706eecbf652be8e36566",
         "40981ba6824c1bfb4286b299783daf442c099f7ab0f58d5c8e46b104f08f01b41ab485472029b71d"
         "36bd1a3d90dc3a41b46d51672ac4c9663a2be063da4bc8d2808ce33e2cccbfc634e1b259060876a0"
         "fbb5a437ebcc8d31c19e4454318745e3987645987a986f2cb0",
         "5892bba88bbbcaaeae769aa06b683d3a17cc04a369881697435e44fed5ff9af57b9e890d4d5c6470"
         "9885d48ae40690ec043baae9705796e4a9ff5a4b8d8b36d7f3fe57cc6cfd6cd005cd3852a85e94ce"
         "6bcd90d0d07839ce09733544ca8e350843248550922ac12818"},
        {0x02, 0x01, 0, 224,
         "aa3fc78b4c1bb61af0a37fa5f623abfc",
         "be406194d30bd75e90eae3d75771ae7b3a026229e70dd43051e3a71c",
         "7e00670100082e0501c1ffff91a1120581250908696e7465726e6574"},
    };
    // clang-format on
    return sets;
}

struct MacSet {
    std::uint32_t count;
    std::uint8_t bearer;
    std::uint8_t direction;
    std::uint64_t bits;
    std::uint32_t mac;
    const char* key;
    const char* message;
};

const std::vector<MacSet>& mac_sets() {
    // clang-format off
    static const std::vector<MacSet> sets{
        {0x38a6f056, 0x1f, 0, 88, 0x731f1165,
         "2bd6459f82c5b300952c49104881ff48",
         "33323462633938613734790000000000"},
        {0x36af6144, 0x18, 1, 254, 0xe3259f6f,
         "7e5e94431e11d73828d739cc6ced4573",
         "b3d3c9170a4e1632f60f861013d22d84b726b6a278d802d1eeaf1321ba5929dc"},
        {0xc7590ea9, 0x17, 0, 511, 0x9a16c77d,
         "d3419be821087acd02123a9248033359",
         "bbb057038809496bcff86d6fbc8ce5b135a06b166054f2d565be8ace75dc851e0bcdd8f07141c495"
         "872fb5d8c0c66a8b6da556663e4e461205d84580bee5bc7e"},
        {0x36af6144, 0x0f, 1, 768, 0xbba74492,
         "83fd23a244a74cf358da3019f1722635",
         "35c68716633c66fb750c266865d53c11ea05b1e9fa49c8398d48e1efa5909d3947902837f5ae96d5"
         "a05bc8d61ca8dbef1b13a4b4abfe4fb1006045b674bb54729304c382be53a5af05556176f6eaa2ef"
         "1d05e4b083181ee674cda5a485f74d7a"},
        {0x36af6144, 0x18, 0, 383, 0x4145e4b0,
         "6832a65cff4473621ebdd4ba26a921fe",
         "d3c53839626820717765667620323837636240981ba6824c1bfb1ab485472029b71d808ce33e2cc3"
         "c0b5fc1f3de8a6dc"},
        {0x7827fab2, 0x05, 1, 2558, 0x0fa2b1ee,
         "5d0a80d8134ae19677824b671e838af4",
         "70dedf2dc42c5cbd3a96f8a0b11418b3608d5733604a2cd36aabc70ce3193bb5153be2d3c06dfdb2"
         "d16e9c357158be6a41d6b861e491db3fbfeb518efcf048d7d58953730ff30c9ec470ffcd663dc342"
         "01c36addc0111c35b38afee7cfdb582e3731f8b4baa8d1a89c06e81199a9716227be344efcb436dd"
         "d0f096c064c3b5e2c399993fc77394f9e09720a811850ef23b2ee05d9e6173609d86e1c0c18ea51a"
         "012a00bb413b9cb8188a703cd6bae31cc67b34b1b00019e6a2b2a690f02671fe7c9ef8dec0094e53"
         "3763478d58d2c5f5b827a0148c5948a96931acf84f465a64e62ce74007e991e37ea823fa0fb21923"
         "b79905b733b631e6c7d6860a3831ac351a9c730c52ff72d9d308eedbab21fde143a0ea17e23edc1f"
         "74cbb3638a2033aaa15464eaa733385dbbeb6fd73509b857e6a419dca1d8907af977fbac4dfa35ec"},
        {0x296f393c, 0x0b, 1, 16448, 0xabf3e651,
         "b3120ffdb2cf6af4e73eaf2ef4ebec69",
         "00000000000000000101010101010101e0958045f3a0bba4e3968346f0a3b8a7c02a018ae6407652"
         "26b987c913e6cbf083570016cf83efbc61c082513e21561a427c009d28c298eface78ed6d56c2d45"
         "05ad032e9c04dc60e73a81696da665c6c48603a57b45ab33221585e68ee3169187fb0239528632dd"
         "656c807ea3248b7b46d002b2b5c7458eb85b9ce95879e0340859055e3b0abbc3eace8719caa80265"
         "c97205d5dc4bcc902fe1839629ed71328a0f0449f588557e6898860e042aecd84b2404c212c9222d"
         "a5bf8a89ef6797870cf50771a60f66a2ee62853657addf04cdde07fa414e11f12b4d81b9b4e8ac53"
         "8ea30666688d881f6c348421992f31b94f8806ed8fccff4c9123b89642527ad613b109bf75167485"
         "f1268bf884b4cd23d29a0934925703d634098f7767f1be7491e708a8bb949a3873708aef4a36239e"
         "50cc08235cd5ed6bbe578668a17b58c1171d0b90e813a9e4f58a89d719b11042d6360b1b0f52deb7"
         "30a58d58faf46315954b0a872691475977dc88c0d733feff54600a0cc1d0300aaaeb94572c6e95b0"
         "1ae90de04f1dce47f87e8fa7bebf77e1dbc20d6ba85cb9143d518b285dfa04b698bf0cf7819f20fa"
         "7a288eb0703d995c59940c7c66de57a9b70f82379b70e2031e450fcfd2181326fcd28d8823baaa80"
         "df6e0f443559647539fd8907c0ffd9d79c130ed81c9afd9b7e848c9fed38443d5d380e53fbdb8ac8"
         "c3d3f06876054f122461107de92fea09c6f6923a188d53afe54a10f60e6e9d5a03d996b5fbc820f8"
         "a637116a27ad04b444a0932dd60fbd12671c11e1c0ec73e789879faa3d42c64d20cd1252742a3768"
         "c25a901585888ecee1e612d9936b403b0775949a66cdfd99a29b1345baa8d9d5400c91024b0a6073"
         "63b013ce5de9ae869d3b8d95b0570b3c2d391422d32450cbcfae96652286e96dec1214a934652798"
         "0a8192eac1c39a3aaf6f15351da6be764df89772ec0407d06e4415befae7c92580df9bf507497c8f"
         "2995160d4e218daacb02944abf83340ce8be1686a960faf90e2d90c55cc6475babc3171a80a36317"
         "4954955d7101dab16ae8179167e21444b443a9eaaa7c91de36d118c39d389f8dd4469a846c9a262b"
         "f7fa18487a79e8de11699e0b8fdf557cb48719d453ba713056109b93a218c89675ac195fb4fb0663"
         "9b3797144955b3c9327d1aec003d42ecd0ea98abf19ffb4af3561a67e77c35bf15c59c2412da881d"
         "b02b1bfbcebfac5152bc99bc3f1d15f771001b7029fedb028f8b852bc4407eb83f891c9ca733254f"
         "dd1e9edb56919ce9fea21c174072521c18319a54b5d4efbebddf1d8b69b1cbf25f489fcc98137254"
         "7cf41d008ef0bca1926f934b735e090b3b251eb33a36f82ed9b29cf4cb944188fa0e1e38dd778f7d"
         "1c9d987b28d132dfb9731fa4f4b416935be49de30516af3578581f2f13f561c0663361941eab249a"
         "4bc123f8d15cd711a956a1bf20fe6eb78aea2373361da0426c79a530c3bb1de0c99722ef1fde39ac"
         "2b00a0a8ee7c800a08bc2264f89f4effe627ac2f0531fb554f6d21d74c590a70adfaa390bdfbb3d6"
         "8e46215cab187d2368d5a71f5ebec081cd3b20c082dbe4cd2faca28773795d6b0c10204b659a939e"
         "f29bbe1088243624429927a7eb576dd3a00ea5e01af5d47583b2272c0c161a806521a16ff9b0a722"
         "c0cf26b025d5836e2258a4f7d4773ac801e4263bc294f43def7fa8703f3a4197463525887652b0b2"
         "a4a2a7cf87f00914871e25039113c7e1618da34064b57a43c463249fb8d05e0f26f4a6d84972e7a9"
         "054824145f91295cdbe39a6f920facc659712b46a54ba295bbe6a90154e91b33985a2bcd420ad5c6"
         "7ec9ad8eb7ac6864db272a516bc94c2839b0a8169a6bf58e1a0c2ada8c883b7bf497a49171268ed1"
         "5ddd2969384e7ff4bf4aab2ec9ecc6529cf629e2df0f08a77a65afa12aa9b505df8b287ef6cc9149"
         "3d1caa39076e28ef1ea028f5118de61ae02bb6aefc3343a050292f199f401857b2bead5e6ee2a1f1"
         "91022f9278016f047791a9d18da7d2a6d27f2e0e51c2f6ea30e8ac49a0604f4c13542e85b68381b9"
         "fdcfa0ce4b2d341354852d360245c536b612af71f3e77c9095ae2dbde504b265733dabfe10a20fc7"
         "d6d32c21ccc72b8b3444ae663d65922d17f82caa2b865cd88913d291a65899026ea1328439723c19"
         "8c36b0c3c8d085bfaf8a320fde334b4a4919b44c2b95f6e8ecf73393f7f0d2a40e60b1d406526b02"
         "2ddc331810b1a5f7c347bd53ed1f105d6a0d30aba477e178889ab2ec55d558deab2630204336962b"
         "4db5b663b6902b89e85b31bc6af50fc50accb3fb9b57b663297031378db47896d7fbaf6c600add2c"
         "67f936db037986db856eb49cf2db3f7da6d23650e438f1884041b013119e4c2ae5af37cccdfb6866"
         "0738b58b3c59d1c0248437472aba1f35ca1fb90cd714aa9f635534f49e7c5bba81c2b6b36fdee21c"
         "a27e347f793d2ce944edb23c8c9b914be10335e350feb5070394b7a4a15c0ca120283568b7bfc254"
         "fe838b137a2147ce7c113a3a4d65499d9e86b87dbcc7f03bbd3a3ab1aa243ece5ba9bcf25f82836c"
         "fe473b2d83e7a7201cd0b96a72451e863f6c3ba664a6d073d1f7b5ed990865d978bd3815d06094fc"
         "9a2aba5221c22d5ab996389e3721e3af5f05beddc2875e0dfaeb39021ee27a41187cbb45ef40c3e7"
         "3bc03989f9a30d12c54ba7d2141da8a875493e65776ef35f97debc2286cc4af9b4623eee902f840c"
         "52f1b8ad658939aef71f3f72b9ec1de21588bd35484ea44436343ff95ead6ab1d8afb1b2a303df1b"
         "71e53c4aea6b2e3e9372be0d1bc99798b0ce3cc10d2a596d565dba82f88ce4cff3b33d5d24e9c083"
         "1124bf1ad54b792532983dd6c3a8b7d0"},
    };
    // clang-format on
    return sets;
}

// The test data gives bits past the length as zero; NEA1 here works on whole octets.
std::vector<std::uint8_t> first_bits(std::vector<std::uint8_t> v, std::size_t bits) {
    v.resize((bits + 7) / 8);
    if (bits % 8 != 0) {
        v.back() = static_cast<std::uint8_t>(v.back() & (0xFF << (8 - bits % 8)));
    }
    return v;
}

} // namespace

TEST(Snow3g, KeystreamMatchesThePublishedWords) {
    struct Set {
        aka_crypto::Snow3g::Words k, iv;
        std::vector<std::uint32_t> z;
    };
    const std::vector<Set> sets{
        {{0x2bd6459f, 0x82c5b300, 0x952c4910, 0x4881ff48},
         {0xea024714, 0xad5c4d84, 0xdf1f9b25, 0x1c0bf45f},
         {0xabee9704, 0x7ac31373}},
        {{0x8ce33e2c, 0xc3c0b5fc, 0x1f3de8a6, 0xdc66b1f3},
         {0xd3c5d592, 0x327fb11c, 0xde551988, 0xceb2f9b7},
         {0xeff8a342, 0xf751480f}},
        {{0x4035c668, 0x0af8c6d1, 0xa8ff8667, 0xb1714013},
         {0x62a54098, 0x1ba6f9b7, 0x4592b0e7, 0x8690f71b},
         {0xa8c874a9, 0x7ae7c4f8}},
        {{0x0ded7263, 0x109cf92e, 0x3352255a, 0x140e0f76},
         {0x6b68079a, 0x41a7c4c9, 0x1befd79f, 0x7fdcc233},
         {0xd712c05c, 0xa937c2a6, 0xeb7eaae3}},
    };
    for (const auto& s : sets) {
        aka_crypto::Snow3g cipher(s.k, s.iv);
        for (const auto z : s.z) {
            EXPECT_EQ(cipher.next(), z);
        }
    }
}

TEST(Nea1, PublishedTestSets) {
    for (const auto& s : cipher_sets()) {
        SCOPED_TRACE(s.key);
        const auto key = key_of<aka_crypto::NasEncKey>(s.key, 1);
        const auto plain = first_bits(bytes(s.plain), s.bits);
        const auto expected = first_bits(bytes(s.ciphered), s.bits);
        const auto out = aka_crypto::nea1_apply(key, s.count, s.bearer, s.direction, plain);
        EXPECT_EQ(first_bits(out, s.bits), expected);
        EXPECT_EQ(aka_crypto::nea1_apply(key, s.count, s.bearer, s.direction, out), plain);
        EXPECT_EQ(aka_crypto::nas_cipher(key, s.count, s.bearer, s.direction, plain), out);
    }
}

TEST(Nia1, Ts33401AnnexC4TestSets) {
    ASSERT_EQ(mac_sets().size(), 7u);
    for (const auto& s : mac_sets()) {
        SCOPED_TRACE(s.key);
        const auto key = key_of<aka_crypto::NasIntKey>(s.key, 1);
        auto message = bytes(s.message);
        EXPECT_EQ(aka_crypto::nia1_mac_bits(key, s.count, s.bearer, s.direction, message, s.bits),
                  s.mac);
        if (s.bits % 8 == 0) {
            message.resize(s.bits / 8);
            EXPECT_EQ(aka_crypto::nas_mac(key, s.count, s.bearer, s.direction, message), s.mac);
        }
    }
}

TEST(Nia1, BitsPastTheLengthDoNotCount) {
    const auto& s = mac_sets()[1]; // 254 bits
    ASSERT_EQ(s.bits, 254u);
    auto message = bytes(s.message);
    message.back() |= 0x03;
    EXPECT_EQ(aka_crypto::nia1_mac_bits(key_of<aka_crypto::NasIntKey>(s.key, 1),
                                        s.count,
                                        s.bearer,
                                        s.direction,
                                        message,
                                        s.bits),
              s.mac);
    EXPECT_THROW(aka_crypto::nia1_mac_bits({}, 0, 0, 0, {0x00}, 9), std::invalid_argument);
}

TEST(NasAlgorithmDispatch, FollowsTheIdentityTheKeyWasDerivedFor) {
    aka_crypto::Kamf kamf{};
    kamf.fill(0x5a);
    const std::vector<std::uint8_t> data{1, 2, 3, 4, 5};
    const auto enc = [&](std::uint8_t id) { return aka_crypto::derive_knas_enc(kamf, id); };
    const auto integ = [&](std::uint8_t id) { return aka_crypto::derive_knas_int(kamf, id); };

    EXPECT_EQ(aka_crypto::nas_cipher(enc(0), 7, 1, 0, data), data);
    EXPECT_EQ(aka_crypto::nas_cipher(enc(1), 7, 1, 0, data),
              aka_crypto::nea1_apply(enc(1), 7, 1, 0, data));
    EXPECT_EQ(aka_crypto::nas_cipher(enc(2), 7, 1, 0, data),
              aka_crypto::nea2_apply(enc(2), 7, 1, 0, data));
    EXPECT_EQ(aka_crypto::nas_mac(integ(1), 7, 1, 0, data),
              aka_crypto::nia1_mac(integ(1), 7, 1, 0, data));
    EXPECT_EQ(aka_crypto::nas_mac(integ(2), 7, 1, 0, data),
              aka_crypto::nia2_mac(integ(2), 7, 1, 0, data));

    // No integrity (NIA0) and ZUC (3) are refused, never replaced by another algorithm.
    EXPECT_THROW(aka_crypto::nas_mac(integ(0), 7, 1, 0, data), std::invalid_argument);
    EXPECT_THROW(aka_crypto::nas_mac(integ(3), 7, 1, 0, data), std::invalid_argument);
    EXPECT_THROW(aka_crypto::nas_cipher(enc(3), 7, 1, 0, data), std::invalid_argument);
}
