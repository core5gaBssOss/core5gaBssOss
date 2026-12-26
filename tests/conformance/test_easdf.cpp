// ADR-0913: the EASDF: DNS messages (RFC 1035, RFC 6891, RFC 7871).

#include <algorithm>
#include <string>

#include "dns.hpp"

#include <gtest/gtest.h>

namespace {

using namespace easdf;

void name(Bytes& out, const std::string& text) {
    std::size_t from = 0;
    while (from < text.size()) {
        const auto dot = std::min(text.find('.', from), text.size());
        out.push_back(static_cast<std::uint8_t>(dot - from));
        out.insert(out.end(),
                   text.begin() + static_cast<std::ptrdiff_t>(from),
                   text.begin() + static_cast<std::ptrdiff_t>(dot));
        from = dot + 1;
    }
    out.push_back(0);
}

Bytes query(const std::string& of, std::uint8_t type = 1) {
    Bytes out{0x12, 0x34, 0x01, 0, 0, 1, 0, 0, 0, 0, 0, 0};
    name(out, of);
    out.insert(out.end(), {0, type, 0, 1});
    return out;
}

const ClientSubnet kSubnet{.family = 1, .source_prefix = 24, .address = {198, 51, 100, 0}};

TEST(EasdfDns, ReadsTheQuestion) {
    const auto got = parse(query("Video.Example.COM", 28));
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->id, 0x1234);
    EXPECT_FALSE(got->response);
    EXPECT_EQ(got->name, "video.example.com");
    EXPECT_EQ(got->type, kTypeAaaa);
    EXPECT_FALSE(got->subnet.has_value());
}

TEST(EasdfDns, PutsTheClientSubnetInAsTheRfcHasIt) {
    const auto plain = query("a.example");
    const auto with = with_subnet(plain, kSubnet);
    // RFC 6891 6.1.2 and RFC 7871 6, octet by octet.
    const Bytes record{0, 0, 41, 0x04, 0xD0, 0, 0,  0, 0,   0,  11,
                       0, 8, 0,  7,    0,    1, 24, 0, 198, 51, 100};
    EXPECT_EQ(Bytes(with.begin() + static_cast<std::ptrdiff_t>(plain.size()), with.end()), record);
    EXPECT_EQ(with[11], 1);
    EXPECT_EQ(parse(with)->subnet, kSubnet);

    const ClientSubnet other{.family = 1, .source_prefix = 20, .address = {10, 1, 0xFF, 0}};
    const auto replaced = parse(with_subnet(with, other));
    ASSERT_TRUE(replaced.has_value());
    EXPECT_EQ(replaced->subnet->address, (Bytes{10, 1, 0xF0, 0})) << "bits behind the prefix are 0";

    const auto without = with_subnet(with, std::nullopt);
    ASSERT_TRUE(parse(without).has_value());
    EXPECT_FALSE(parse(without)->subnet.has_value());
    EXPECT_EQ(without.size(), plain.size() + 11) << "the OPT record itself stays";
    EXPECT_EQ(with_subnet(plain, std::nullopt), plain);
}

TEST(EasdfDns, KeepsTheOtherOptionsAndDropsWhatFollows) {
    auto packet = query("a.example");
    packet[11] = 2;
    const Bytes opt{0, 0, 41, 0x10, 0, 0, 0, 0x80, 0, 0,  18, 0, 10, 0, 3,
                    7, 7, 7,  0,    8, 0, 7, 0,    1, 24, 0,  1, 2,  3};
    packet.insert(packet.end(), opt.begin(), opt.end());
    const Bytes last{0, 0, 16, 0, 1, 0, 0, 0, 0, 0, 1, 0};
    packet.insert(packet.end(), last.begin(), last.end());
    ASSERT_TRUE(parse(packet).has_value());
    const auto out = with_subnet(packet, kSubnet);
    EXPECT_EQ(parse(out)->subnet, kSubnet);
    EXPECT_EQ(out[11], 1);
    const Bytes cookie{0, 10, 0, 3, 7, 7, 7};
    EXPECT_NE(std::search(out.begin(), out.end(), cookie.begin(), cookie.end()), out.end());
    EXPECT_NE(std::search(out.begin(), out.end(), opt.begin(), opt.begin() + 9), out.end())
        << "size and DO bit as they were";
}

TEST(EasdfDns, AnswersAQuestionItself) {
    const auto asked = query("a.example");
    const auto out = answer(asked, {{192, 0, 2, 7}, Bytes(16, 1), {192, 0, 2, 8}}, 60);
    const auto got = parse(out);
    ASSERT_TRUE(got.has_value());
    EXPECT_TRUE(got->response);
    EXPECT_EQ(got->id, 0x1234);
    EXPECT_EQ(got->addresses, (std::vector<Bytes>{{192, 0, 2, 7}, {192, 0, 2, 8}}));
    EXPECT_EQ(got->answer_names, std::vector<std::string>{"a.example"});
    EXPECT_TRUE(parse(answer(query("a.example", 15), {{192, 0, 2, 7}}, 60))->addresses.empty());
    EXPECT_EQ(failure(asked, kServFail)[3] & 0x0F, 2);
}

TEST(EasdfDns, SendsALongAnswerOverTcp) {
    const auto asked = query("a.example");
    const auto lengthy = answer(asked, std::vector<Bytes>(40, Bytes{192, 0, 2, 7}), 60);
    ASSERT_GT(lengthy.size(), 512U);
    const auto cut = for_udp(asked, lengthy);
    EXPECT_LE(cut.size(), 512U);
    EXPECT_NE(cut[2] & 0x02, 0) << "TC";
    EXPECT_TRUE(parse(cut).has_value());
    EXPECT_EQ(for_udp(with_subnet(asked, kSubnet), lengthy), lengthy) << "asked with 1232 octets";
}

TEST(EasdfDns, RefusesWhatIsBroken) {
    const auto good = with_subnet(query("video.example.com"), kSubnet);
    for (std::size_t i = 0; i < good.size(); ++i) {
        const Bytes cut(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(i));
        EXPECT_FALSE(parse(cut).has_value()) << i;
        EXPECT_NO_THROW((void)with_subnet(cut, std::nullopt));
        EXPECT_NO_THROW((void)for_udp(cut, cut));
    }
    Bytes loop{0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xC0, 12, 0, 1, 0, 1};
    EXPECT_FALSE(parse(loop).has_value()) << "a name that points at itself";
    auto dotted = query("ab.example");
    dotted[13] = '.';
    EXPECT_FALSE(parse(dotted).has_value()) << "a dot inside a label";
    auto two = query("a.example");
    two[5] = 2;
    EXPECT_FALSE(parse(two).has_value());
}

} // namespace
