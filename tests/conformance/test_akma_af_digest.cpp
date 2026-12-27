// ADR-0906: HTTP Digest with AKMA keys (RFC 7616, TS 24.109 annex K).

#include <chrono>
#include <string>

#include "app_keys/key_source.hpp"
#include "digest_auth.hpp"

#include <gtest/gtest.h>

namespace {

using akma_af::DigestAuth;
using namespace std::chrono_literals;

const auto kNow = DigestAuth::Clock::from_time_t(1'800'000'000);

struct Phone {
    explicit Phone(const DigestAuth& af, const std::string& qop = "auth-int")
        : digest(*akma_af::parse_digest(af.challenge(false, kNow))) {
        digest["username"] = "rid678.tid01@5gc.mnc070.mcc999.3gppnetwork.org";
        digest["uri"] = request.target;
        digest["qop"] = qop;
        digest["cnonce"] = "c";
        count("00000001");
    }
    void count(const std::string& nc) {
        digest["nc"] = nc;
        digest["response"] =
            akma_af::digest_response(digest, "secret", request.method, request.body);
    }

    akma_af::DigestRequest request{.method = "POST", .target = "/a?b=c", .body = "text"};
    std::map<std::string, std::string> digest;
};

} // namespace

// RFC 7616 3.9.1, the SHA-256 example.
TEST(AkmaAfDigest, TheRfcExampleGivesTheRfcResponse) {
    const auto digest = akma_af::parse_digest(
        "Digest username=\"Mufasa\", realm=\"http-auth@example.org\", uri=\"/dir/index.html\", "
        "algorithm=SHA-256, nonce=\"7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v\", nc=00000001, "
        "cnonce=\"f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ\", qop=auth, "
        "response=\"753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf8db5856cb6c1\", "
        "opaque=\"FQhe/qaU925kfnzjCev0ciny7QMkPqMAFRtzCUYo5tdS\"");
    ASSERT_TRUE(digest.has_value());
    EXPECT_EQ(akma_af::digest_response(*digest, "Circle of Life", "GET", ""),
              digest->at("response"));
}

TEST(AkmaAfDigest, BrokenHeadersAreRefused) {
    EXPECT_EQ(akma_af::parse_digest("digest a=\"x\\\"y\" , B=z")->at("a"), "x\"y");
    EXPECT_EQ(akma_af::parse_digest("digest a=\"x\\\"y\" , B=z")->at("b"), "z");
    for (const char* header : {"",
                               "Basic abc",
                               "Digest a",
                               "Digest a=\"x",
                               "Digest a=\"x\\",
                               "Digest a=1, a=2",
                               "Digest a=\"1\"b=2",
                               "Digest =1"}) {
        EXPECT_FALSE(akma_af::parse_digest(header).has_value()) << header;
    }
}

TEST(AkmaAfDigest, OnlyTheWholeRequestAsItWasSignedIsAccepted) {
    using Verdict = DigestAuth::Verdict;
    DigestAuth af("3GPP-bootstrapping-akma@af.example.com", 60s);
    Phone phone(af);
    EXPECT_EQ(af.user_of(phone.digest, phone.request), phone.digest.at("username"));
    EXPECT_EQ(af.verify(phone.digest, phone.request, "other", kNow), Verdict::Wrong);
    for (auto change : {&akma_af::DigestRequest::method,
                        &akma_af::DigestRequest::target,
                        &akma_af::DigestRequest::body}) {
        auto other = phone.request;
        other.*change += "x";
        EXPECT_EQ(af.verify(phone.digest, other, "secret", kNow), Verdict::Wrong);
    }
    EXPECT_EQ(af.verify(phone.digest, phone.request, "secret", kNow), Verdict::Ok);
    EXPECT_EQ(af.verify(phone.digest, phone.request, "secret", kNow), Verdict::Stale) << "replay";
    phone.count("00000002");
    EXPECT_EQ(af.verify(phone.digest, phone.request, "secret", kNow), Verdict::Ok);
    phone.count("00000003");
    EXPECT_EQ(af.verify(phone.digest, phone.request, "secret", kNow + 61s), Verdict::Stale);

    // A challenge of another AF, or none at all.
    const DigestAuth other_af("3GPP-bootstrapping-akma@af.example.com", 60s);
    EXPECT_FALSE(af.user_of(Phone(other_af).digest, phone.request).has_value());
    const DigestAuth other_realm("3GPP-bootstrapping-akma@af2.example.com", 60s);
    EXPECT_FALSE(af.user_of(Phone(other_realm).digest, phone.request).has_value());
}

// TS 33.220 H.3, NOTE 4's example.
TEST(AkmaAfDigest, TheAfIdHasTheCipherSuite) {
    EXPECT_EQ(app_keys::af_id("af.example.com", app_keys::digest_protocol(0xC02B)),
              "af.example.com.010001c02b");
}
