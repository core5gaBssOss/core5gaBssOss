// ADR-1105: our media descriptions in a running call, RFC 3264 and TS 26.114 6.2.10, 6.2.13.

#include <algorithm>
#include <map>
#include <optional>
#include <string>

#include "channels.hpp"
#include "own_media.hpp"

#include <gtest/gtest.h>

namespace {

using imsas::SideSdp;
using Changes = std::map<std::string, std::optional<std::string>>;

std::string sdp(const std::string& user, int version, const std::string& media) {
    return "v=0\r\no=" + user + " 7 " + std::to_string(version) +
           " IN IP4 10.0.0.1\r\ns=-\r\nc=IN IP4 10.0.0.1\r\nt=0 0\r\n" + media;
}
const std::string kVoice = "m=audio 4000 RTP/AVP 96\r\na=rtpmap:96 AMR-WB/16000\r\n";
const std::string kVideo = "m=video 4002 RTP/AVP 97\r\n";
const std::string kOurs = "m=application 28000 UDP/DTLS/SCTP webrtc-datachannel\r\na=x:1\r\n";
const std::string kTheirs = "m=application 9000 UDP/DTLS/SCTP webrtc-datachannel\r\n";

TEST(OwnMedia, ChangesNothingBeforeThereIsSome) {
    SideSdp side;
    EXPECT_FALSE(side.own_offer({{"app", kOurs}}).has_value()) << "no SDP yet";
    const auto offer = sdp("a", 1, kVoice);
    EXPECT_EQ(side.to_side(offer, true), offer);
    EXPECT_EQ(side.from_side(offer, false), offer);
    EXPECT_FALSE(side.touched());
}

TEST(OwnMedia, IsThereForOneSideOnly) {
    SideSdp b; // the called side; its caller is "a"
    b.to_side(sdp("a", 1, kVoice), true);
    EXPECT_EQ(b.own_offer({{"app", kOurs}}).value(), sdp("a", 2, kVoice + kOurs));
    b.own_answer(sdp("b", 2, kVoice + kTheirs));
    EXPECT_EQ(b.ours("app"), kTheirs);

    // "a" adds video: it does not know of our line, which keeps its place.
    EXPECT_EQ(b.to_side(sdp("a", 2, kVoice + kVideo), true), sdp("a", 3, kVoice + kOurs + kVideo));
    EXPECT_EQ(b.from_side(sdp("b", 3, kVoice + kTheirs + kVideo), false),
              sdp("b", 3, kVoice + kVideo));
    // The same once more: the same version.
    EXPECT_EQ(b.to_side(sdp("a", 2, kVoice + kVideo), true), sdp("a", 3, kVoice + kOurs + kVideo));

    // "b" offers: it has our line in it, and one more.
    EXPECT_EQ(b.from_side(sdp("b", 4, kVoice + kTheirs + kVideo + kVideo), true),
              sdp("b", 4, kVoice + kVideo + kVideo));
    EXPECT_EQ(b.to_side(sdp("a", 3, kVoice + kVideo + kVideo), false),
              sdp("a", 4, kVoice + kOurs + kVideo + kVideo));

    // It ends: the line stays, with port 0.
    const auto end = b.own_offer({{"app", std::nullopt}}).value();
    EXPECT_EQ(
        end,
        sdp("a",
            5,
            kVoice + "m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\n" + kVideo + kVideo));
}

TEST(OwnMedia, GoesWhenTheSideRefuses) {
    SideSdp b;
    b.to_side(sdp("a", 1, kVoice), true);
    b.own_offer({{"app", kOurs}});
    b.own_refused(); // 488: RFC 3261 14.1, all is as before
    EXPECT_EQ(b.to_side(sdp("a", 2, kVoice), true), sdp("a", 3, kVoice))
        << "the side may have seen version 2";
}

TEST(OwnMedia, TheLastLineMayHaveNoEnd) {
    SideSdp b;
    b.to_side("v=0\r\no=a 1 1 IN IP4 1.1.1.1\r\nm=audio 1 RTP/AVP 0", true);
    EXPECT_EQ(b.own_offer({{"app", kOurs}}).value(),
              "v=0\r\no=a 1 2 IN IP4 1.1.1.1\r\nm=audio 1 RTP/AVP 0\r\n" + kOurs);
}

TEST(OwnMedia, IsWhatPhonesOfTs26114Read) {
    imsas::ChannelMedia media{
        .ip = "10.9.9.9",
        .port = 28000,
        .sctp_port = 5000,
        .fingerprints = {"SHA-256 AB:CD"},
        .tls_id = "abcdefghijklmnopqrst",
        .setup = "actpass",
        .streams =
            {{.id = 1000, .subprotocol = "http", .ordered = true, .max_retry = {}, .max_time = {}},
             {.id = 1002, .subprotocol = "", .ordered = false, .max_retry = 3, .max_time = {}}},
        .application = "draw \"it\"",
        .with_server = true};
    const auto text = imsas::to_text(media);
    EXPECT_NE(text.find("a=dcmap:1000 subprotocol=\"http\"\r\n"), std::string::npos) << text;
    EXPECT_NE(text.find("a=dcmap:1002 ordered=false;max-retr=3\r\n"), std::string::npos) << text;
    EXPECT_NE(text.find("a=3gpp-req-app:\"draw %22it%22\";1000-Server 1002-Server\r\n"),
              std::string::npos)
        << text;
    const auto all = imsas::data_media(sdp("a", 1, kVoice + text));
    ASSERT_EQ(all.size(), 1U);
    EXPECT_EQ(all[0].index, 1U);
    EXPECT_TRUE(all[0].understood);
    EXPECT_EQ(all[0].channels.size(), 2U);
    EXPECT_EQ(all[0].sctp_port, 5000U);
    EXPECT_EQ(all[0].tls_id, media.tls_id);
    EXPECT_EQ(imsas::address_in(text, ""), "10.9.9.9");
    EXPECT_EQ(imsas::address_in(kVoice, "v=0\r\nc=IN IP4 10.0.0.1/127\r\n"), "10.0.0.1");
}

} // namespace
