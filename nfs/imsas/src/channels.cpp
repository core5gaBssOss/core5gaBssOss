#include "channels.hpp"

#include <charconv>
#include <map>
#include <optional>
#include <sstream>
#include <vector>

namespace imsas {
namespace {

std::optional<std::uint32_t> number(const std::string& text) {
    std::uint32_t out = 0;
    const auto* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out);
    return r.ec == std::errc{} && r.ptr == end && !text.empty() ? std::optional(out) : std::nullopt;
}

struct Media {
    bool accepted = false;
    std::string used_by;
    std::map<std::uint32_t, bool> streams; // number: is its subprotocol "http"
    std::map<std::uint32_t, std::string> application_of;
    std::string application; // for the streams that no attribute lists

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
};

} // namespace

std::set<Channel> channels_of(const std::string& sdp) {
    std::set<Channel> out;
    std::optional<Media> media;
    std::istringstream lines(sdp);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with("m=")) {
            if (media) {
                media->add_to(out);
            }
            media.emplace();
            std::istringstream fields(line.substr(2));
            std::string kind;
            std::string port;
            std::string protocol;
            std::string format;
            fields >> kind >> port >> protocol >> format;
            const auto first_port = number(port.substr(0, port.find('/')));
            media->accepted = kind == "application" && format == "webrtc-datachannel" &&
                              first_port.value_or(0) != 0;
        } else if (!media) {
            continue;
        } else if (line.starts_with("a=dcmap:")) {
            const auto space = line.find(' ');
            if (const auto stream = number(line.substr(8, space - 8))) {
                media->streams[*stream] = line.find("subprotocol=\"http\"") != std::string::npos;
            }
        } else if (line.starts_with("a=3gpp-bdc-used-by:")) {
            media->used_by = line.substr(19);
        } else if (line.starts_with("a=3gpp-req-app:")) {
            media->application_line(line.substr(15));
        }
    }
    if (media) {
        media->add_to(out);
    }
    return out;
}

} // namespace imsas
