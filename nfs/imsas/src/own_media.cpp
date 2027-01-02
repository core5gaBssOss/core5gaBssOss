#include "own_media.hpp"

#include <algorithm>
#include <charconv>
#include <ranges>
#include <sstream>
#include <string_view>
#include <utility>

namespace imsas {
namespace {

// RFC 4566 5.2: o=<username> <sess-id> <sess-version> ...
struct Version {
    std::size_t at = std::string::npos;
    std::size_t length = 0;
    std::uint64_t value = 0;
};
Version version_in(const std::string& sdp) {
    Version out;
    const auto line = sdp.starts_with("o=") ? 0 : sdp.find("\no=");
    if (line == std::string::npos) {
        return out;
    }
    const auto first = sdp.find(' ', line);
    const auto second = first == std::string::npos ? first : sdp.find(' ', first + 1);
    const auto third = second == std::string::npos ? second : sdp.find(' ', second + 1);
    if (third == std::string::npos) {
        return out;
    }
    const auto r = std::from_chars(sdp.data() + second + 1, sdp.data() + third, out.value);
    if (r.ec == std::errc{} && r.ptr == sdp.data() + third) {
        out.at = second + 1;
        out.length = third - second - 1;
    }
    return out;
}
std::string with_version(std::string sdp, std::uint64_t value) {
    if (const auto v = version_in(sdp); v.at != std::string::npos) {
        sdp.replace(v.at, v.length, std::to_string(value));
    }
    return sdp;
}

// RFC 3264 6: a refused description keeps its line, with port 0.
std::string refused(const std::string& media) {
    const auto line = media.substr(0, media.find('\n') + 1);
    const auto first = line.find(' ');
    const auto second = line.find(' ', first + 1);
    return first == std::string::npos || second == std::string::npos
               ? line
               : line.substr(0, first) + " 0" + line.substr(second);
}

} // namespace

std::string Sections::whole() const {
    auto out = session;
    for (const auto& one : media) {
        out += one;
    }
    return out;
}

Sections sections_of(const std::string& sdp) {
    Sections out;
    for (std::size_t at = 0; at < sdp.size();) {
        const auto end = std::min(sdp.find('\n', at), sdp.size() - 1) + 1;
        auto line = sdp.substr(at, end - at);
        at = end;
        if (line.starts_with("m=")) {
            out.media.emplace_back();
        }
        if (at == sdp.size() && !line.ends_with('\n')) {
            line += "\r\n"; // another description can follow
        }
        (out.media.empty() ? out.session : out.media.back()) += line;
    }
    return out;
}

std::string SideSdp::with_ours(const Sections& passing) {
    Sections out{.session = passing.session, .media = {}};
    for (const auto& slot : now_.slots) {
        if (!slot.passing.has_value()) {
            out.media.push_back(now_.texts.at(slot.own));
        } else if (*slot.passing < passing.media.size()) {
            out.media.push_back(passing.media[*slot.passing]);
        }
    }
    return out.whole();
}

// RFC 3264 8: the version goes up by one with each change, and only then.
std::string SideSdp::versioned(const std::string& sdp) {
    const auto before = version_in(last_sent_);
    if (before.at == std::string::npos) {
        last_sent_ = sdp;
        return sdp;
    }
    const auto same = with_version(sdp, before.value);
    last_sent_ = same == last_sent_ ? same : with_version(sdp, before.value + 1);
    return last_sent_;
}

std::string SideSdp::to_side(const std::string& sdp, bool offer) {
    now_.passing = sdp;
    const auto passing = sections_of(sdp);
    if (!touched_) {
        now_.slots.clear();
        for (std::size_t i = 0; i < passing.media.size(); ++i) {
            now_.slots.push_back({.passing = i, .own = {}});
        }
        last_sent_ = sdp;
        return sdp;
    }
    if (offer) { // new ones come after all that are there
        const auto known = static_cast<std::size_t>(std::ranges::count_if(
            now_.slots, [](const Slot& slot) { return slot.passing.has_value(); }));
        for (auto i = known; i < passing.media.size(); ++i) {
            now_.slots.push_back({.passing = i, .own = {}});
        }
    }
    return versioned(with_ours(passing));
}

std::string SideSdp::from_side(const std::string& sdp, bool offer) {
    if (!touched_) {
        return sdp;
    }
    const auto all = sections_of(sdp);
    Sections out{.session = all.session, .media = {}};
    for (std::size_t i = 0; i < all.media.size(); ++i) {
        if (i >= now_.slots.size()) {
            if (!offer) {
                break; // an answer has no more than its offer
            }
            const auto next = static_cast<std::size_t>(std::ranges::count_if(
                now_.slots, [](const Slot& slot) { return slot.passing.has_value(); }));
            now_.slots.push_back({.passing = next, .own = {}});
        }
        if (now_.slots[i].passing.has_value()) {
            out.media.push_back(all.media[i]);
        } else {
            heard(now_.slots[i].own, all.media[i], offer);
        }
    }
    return out.whole();
}

std::optional<std::string>
SideSdp::own_offer(const std::map<std::string, std::optional<std::string>>& changes) {
    if (now_.passing.empty()) {
        return std::nullopt;
    }
    before_ = now_;
    touched_ = true;
    for (const auto& [id, text] : changes) {
        const bool there = now_.texts.contains(id);
        if (text.has_value()) {
            now_.texts[id] = *text;
        } else if (there) {
            now_.texts[id] = refused(now_.texts.at(id));
        } else {
            continue;
        }
        if (!there) {
            now_.slots.push_back({.passing = {}, .own = id});
        }
    }
    return versioned(with_ours(sections_of(now_.passing)));
}

void SideSdp::own_answer(const std::string& sdp) {
    before_.reset();
    (void)from_side(sdp, false);
}

void SideSdp::own_refused() {
    if (before_.has_value()) {
        now_ = std::move(*before_);
        before_.reset();
    }
}

void SideSdp::heard(const std::string& id, const std::string& text, bool offer) {
    answers_[id] = text;
    auto& own = now_.texts.at(id);
    const auto port_of = [](const std::string& media) {
        const auto from = media.find(' ') + 1;
        return media.substr(from, media.find(' ', from) - from);
    };
    if (port_of(text) == "0") {
        if (port_of(own) != "0") {
            own = refused(own);
            closed_.push_back(id);
        }
        return;
    }
    // RFC 8842 5.3, 5.5: with the first answer the roles are given, and they stay.
    constexpr std::string_view kOpen = "a=setup:actpass";
    if (const auto at = own.find(kOpen); at != std::string::npos && !offer) {
        own.replace(at,
                    kOpen.size(),
                    text.contains("a=setup:active") ? "a=setup:passive" : "a=setup:active");
    }
}

void SideSdp::back_to(const SideSdp& before) {
    auto sent = std::move(last_sent_);
    *this = before;
    last_sent_ = std::move(sent);
}

std::vector<std::string> SideSdp::closed() {
    return std::exchange(closed_, {});
}

std::string SideSdp::ours(const std::string& id) const {
    const auto it = answers_.find(id);
    return it == answers_.end() ? std::string() : it->second;
}

std::string to_text(const ChannelMedia& media) {
    std::ostringstream out;
    const auto line = [&out](const auto&... parts) { (out << ... << parts) << "\r\n"; };
    line("m=application ", media.port, " UDP/DTLS/SCTP webrtc-datachannel");
    line("c=IN IP4 ", media.ip);
    line("a=max-message-size:65536");
    line("a=sctp-port:", media.sctp_port);
    line("a=setup:", media.setup);
    for (const auto& fingerprint : media.fingerprints) {
        line("a=fingerprint:", fingerprint);
    }
    if (!media.tls_id.empty()) {
        line("a=tls-id:", media.tls_id);
    }
    std::string ids;
    for (const auto& stream : media.streams) {
        std::string more;
        if (!stream.subprotocol.empty()) {
            more += ";subprotocol=\"" + stream.subprotocol + '"';
        }
        if (!stream.ordered) {
            more += ";ordered=false";
        }
        if (stream.max_retry.has_value()) {
            more += ";max-retr=" + std::to_string(*stream.max_retry);
        } else if (stream.max_time.has_value()) {
            more += ";max-time=" + std::to_string(*stream.max_time);
        }
        line("a=dcmap:", stream.id, more.empty() ? "" : " ", more.empty() ? "" : more.substr(1));
        ids += (ids.empty() ? "" : " ") + std::to_string(stream.id) +
               (media.with_server ? "-Server" : "-UE");
    }
    if (!media.application.empty()) {
        // quoted-string of TS 26.114 6.2.13.2
        std::string quoted;
        for (const unsigned char c : media.application) {
            if (c < 0x20 || c > 0x7e || c == '"' || c == '%') {
                constexpr const char* kHex = "0123456789ABCDEF";
                quoted += {'%', kHex[c >> 4U], kHex[c & 15U]};
            } else {
                quoted += static_cast<char>(c);
            }
        }
        line("a=3gpp-req-app:\"", quoted, "\";", ids);
    }
    return out.str();
}

std::string address_in(const std::string& media, const std::string& session) {
    for (const auto* text : {&media, &session}) {
        const auto at = text->find("\nc=IN IP4 ");
        if (at != std::string::npos) {
            const auto from = at + 10;
            return text->substr(from, text->find_first_of("/ \r\n", from) - from);
        }
    }
    return {};
}

} // namespace imsas
