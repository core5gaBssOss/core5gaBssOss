#include "channels.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <sstream>
#include <utility>

namespace imsas {
namespace {

std::optional<std::uint32_t> number(const std::string& text) {
    std::uint32_t out = 0;
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out);
    return r.ec == std::errc{} && r.ptr == end && !text.empty() ? std::optional(out) : std::nullopt;
}

std::string upper(std::string text) {
    std::ranges::transform(
        text, text.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

struct Media {
    bool live = false;     // the port is not 0
    bool sctp = false;     // by its protocol
    bool accepted = false; // live, and data channels by its format
    std::optional<std::uint32_t> sctp_port;
    std::vector<std::string> fingerprints;
    std::string tls_id;
    std::string setup;
    std::string used_by;
    std::map<std::uint32_t, bool> streams; // number: is its subprotocol "http"
    std::map<std::uint32_t, std::string> application_of;
    std::string application; // for the streams that no attribute lists
    bool unreadable = false; // a dcmap line without a stream number

    void add_to(std::set<Channel>& out) const {
        if (!accepted) {
            return;
        }
        for (const auto& [stream, http] : streams) {
            if (stream < 1000) {
                if (http) {
                    out.insert({.stream = stream,
                                .bootstrap = true,
                                .used_by = used_by,
                                .application = {}});
                }
                continue;
            }
            const auto named = application_of.find(stream);
            out.insert(
                {.stream = stream,
                 .bootstrap = false,
                 .used_by = {},
                 .application = named == application_of.end() ? application : named->second});
        }
    }

    // 3gpp-req-app-value: the quoted application ID, then parameters with ";" before each.
    void application_line(const std::string& value) {
        const auto close = value.find('"', 1);
        if (!value.starts_with('"') || close == std::string::npos) {
            return;
        }
        const auto id = value.substr(1, close - 1);
        bool listed = false;
        std::istringstream parameters(value.substr(close + 1));
        std::string parameter;
        while (std::getline(parameters, parameter, ';')) {
            std::istringstream items(parameter); // app-dc-info: "1000-UE 1001-Server"
            std::string item;
            while (items >> item) {
                if (const auto stream = number(item.substr(0, item.find('-')));
                    stream && *stream >= 1000) {
                    application_of[*stream] = id;
                    listed = true;
                }
            }
        }
        if (!listed) {
            application = id;
        }
    }

    void line(const std::string& text) {
        if (text.starts_with("a=dcmap:")) {
            const auto space = text.find(' ');
            if (const auto stream = number(text.substr(8, space - 8))) {
                streams[*stream] = text.find("subprotocol=\"http\"") != std::string::npos;
            } else {
                unreadable = true;
            }
        } else if (text.starts_with("a=3gpp-bdc-used-by:")) {
            used_by = text.substr(19);
        } else if (text.starts_with("a=3gpp-req-app:")) {
            application_line(text.substr(15));
        } else if (text.starts_with("a=sctp-port:")) {
            sctp_port = number(text.substr(12));
        } else if (text.starts_with("a=fingerprint:")) {
            fingerprints.push_back(upper(text.substr(14)));
        } else if (text.starts_with("a=tls-id:")) {
            tls_id = text.substr(9);
        } else if (text.starts_with("a=setup:")) {
            setup = text.substr(8);
        }
    }

    DataMedia data(std::size_t index, const Media& session) const {
        DataMedia out{.index = index,
                      .channels = {},
                      .understood = false,
                      .sctp_port = sctp_port,
                      .fingerprints = fingerprints.empty() ? session.fingerprints : fingerprints,
                      .tls_id = tls_id.empty() ? session.tls_id : tls_id,
                      .setup = setup.empty() ? session.setup : setup};
        add_to(out.channels);
        out.understood =
            !unreadable && !out.channels.empty() && out.channels.size() == streams.size();
        return out;
    }
};

struct Description {
    Media session; // what stands before the first "m="
    std::vector<Media> media;
};

Description parse(const std::string& sdp) {
    Description out;
    std::istringstream lines(sdp);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.starts_with("m=")) {
            (out.media.empty() ? out.session : out.media.back()).line(line);
            continue;
        }
        std::istringstream fields(line.substr(2));
        std::string kind;
        std::string port;
        std::string protocol;
        std::string format;
        fields >> kind >> port >> protocol >> format;
        Media media;
        // A port that is no number is not taken for 0.
        media.live = number(port.substr(0, port.find('/'))) != 0U;
        media.sctp = upper(protocol).find("SCTP") != std::string::npos;
        media.accepted = media.live && number(port.substr(0, port.find('/'))) &&
                         kind == "application" && format == "webrtc-datachannel";
        out.media.push_back(std::move(media));
    }
    return out;
}

} // namespace

std::set<Channel> channels_of(const std::string& sdp) {
    std::set<Channel> out;
    for (const auto& media : parse(sdp).media) {
        media.add_to(out);
    }
    return out;
}

std::vector<DataMedia> data_media(const std::string& sdp) {
    const auto description = parse(sdp);
    std::vector<DataMedia> out;
    for (std::size_t i = 0; i < description.media.size(); ++i) {
        const auto& media = description.media[i];
        if (media.live && (media.sctp || media.accepted)) {
            out.push_back(media.data(i, description.session));
        }
    }
    return out;
}

std::string without_media(const std::string& sdp, const std::set<std::size_t>& indexes) {
    std::string out;
    std::size_t media = 0;
    for (std::size_t at = 0; at < sdp.size();) {
        const auto end = std::min(sdp.find('\n', at), sdp.size() - 1) + 1;
        auto line = sdp.substr(at, end - at);
        at = end;
        if (line.starts_with("m=")) {
            const auto port = line.find_first_not_of(" \t", line.find_first_of(" \t"));
            if (indexes.contains(media++) && port != std::string::npos) {
                const auto after = line.find_first_of(" \t\r\n", port);
                line.replace(port, std::min(after, line.size()) - port, "0");
            }
        }
        out += line;
    }
    return out;
}

} // namespace imsas
