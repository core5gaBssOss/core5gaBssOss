#pragma once

// The media contexts of the MF (ADR-1104): Nmf_MRM, TS 29.176 V19.7.0 5.2.2 and 6.1.6
// (TS29176_Nmf_MRM.yaml). A context joins the ends of data channels: of phones on Mb, of the DCSF
// on MDC1 and of applications on MDC2, in the three ways of TS 23.228 V19.8.0 AC.6.
//
// How ends are joined: one with MDC1 or MDC2 talks to that. One without talks to the other
// terminations of its context, stream by stream: what comes on a stream goes to each end that has
// the same stream. TS 29.176 does not say it in words; it is how the terminations of a context are
// meant since H.248.
//
// DISCLOSED: data channels only, no sound, no pictures, no AR and no avatars. No ICE (engine.hpp).
// IPv4 and addresses, no names. Contexts live as long as this process.

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "data_channel/engine.hpp"
#include "http_lines.hpp"

namespace mf {

struct Refusal {
    int status = 0;
    std::string cause; // TS 29.176 table 6.1.7.3-1, TS 29.500 table 5.2.7.2-1
    std::string why;
};

class MediaContexts {
public:
    using Clock = std::chrono::steady_clock;
    struct Settings {
        std::string mb_address;  // towards phones
        std::string mdc_address; // towards the DCSF and applications
        std::uint16_t first_port = 0;
        std::uint16_t last_port = 0;
        std::size_t most = 0;           // contexts
        std::chrono::seconds unused{0}; // a context whose ends are all down goes after that
    };

    MediaContexts(Settings settings,
                  const data_channel::Certificate& certificate,
                  data_channel::Engine& engine,
                  HttpLines& lines);

    // `wanted`: MediaContext. The answer has what the MF gave: its ID, addresses, fingerprints.
    tl::expected<nlohmann::json, Refusal> create(const std::string& owner,
                                                 const nlohmann::json& wanted);
    // `changes`: RFC 6902. Nothing: it only took something away.
    tl::expected<std::optional<nlohmann::json>, Refusal>
    update(const std::string& owner, const std::string& id, const nlohmann::json& changes);
    std::optional<Refusal> remove(const std::string& owner, const std::string& id);
    void sweep(Clock::time_point now);

    struct Counts {
        std::size_t contexts = 0;
        std::size_t up = 0; // ends of phones with a connection
    };
    Counts counts() const;

private:
    using End = data_channel::Engine::Id;
    struct Media {
        nlohmann::json info; // MediaInfo, as it is shown
        std::string termination;
        std::vector<std::uint16_t> ports;
        End mb = 0;  // 0: none
        End mdc = 0; // of an application over SCTP or UDP
        bool mb_connected = false;
        bool mdc_connected = false;
        std::map<std::uint16_t, HttpLines::Id> lines;
        std::vector<std::uint16_t> streams;
        std::string mode;
    };
    struct Context {
        std::string owner;
        std::map<std::string, Media> medias;    // by mediaId
        std::vector<std::string> order;         // the terminations, as they are shown
        Clock::time_point since = Clock::now(); // all its ends are down
        std::uint64_t octets = 0;               // of its relays, at the last look
    };
    struct Way { // where the messages of one end go, by stream
        std::map<std::uint16_t, std::vector<End>> ends;
        std::map<std::uint16_t, HttpLines::Id> lines;
    };

    std::optional<Refusal> check(const nlohmann::json& media) const;
    std::optional<Refusal> set(Context& context, const nlohmann::json& wanted);
    std::optional<Refusal> start(Media& media);
    std::optional<Refusal> change(Media& media, const nlohmann::json& wanted) const;
    void connect(Media& media);
    void stop(Media& media);
    void join(const Context& context);
    static nlohmann::json shown(const std::string& id, const Context& context);
    std::optional<End> open(bool mb, bool relay, Media& media, std::uint16_t& port);
    void heard(End from, data_channel::Message message);

    const Settings settings_;
    const std::string fingerprint_;
    data_channel::Engine& engine_;
    HttpLines& lines_;
    mutable std::mutex mutex_; // requests, one after the other; never in a callback
    std::map<std::string, Context> contexts_;
    std::set<std::uint16_t> ports_; // in use
    std::uint16_t next_port_;
    mutable std::mutex ways_mutex_; // of the callbacks; never while the engine is asked
    std::map<End, Way> ways_;
    std::map<End, data_channel::State> states_;
};

} // namespace mf
