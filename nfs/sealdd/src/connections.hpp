#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <tl/expected.hpp>
#include <vector>

#include "messages.hpp"
#include "policies.hpp"
#include "relay.hpp"
#include "services.hpp"

namespace sealdd {

// ConnInfo of TS29548_SDD_Transmission.yaml.
nlohmann::json conn_info(const std::string& host, std::uint16_t port);
// Nothing: it has not one place, or a URI that is none of a transport ("udp://host:port").
std::optional<Endpoint> read_conn_info(const nlohmann::json& info);

// The flow of one phone to one application server, TS 23.433 9.2.2.2.
struct Connection {
    std::string id; // the GPSI and the number of the flow
    std::string service, owner;
    std::string gpsi;
    nlohmann::json user;  // ValTargetUe
    nlohmann::json names; // all it is called: valUserId, valUeId
    std::uint16_t flow = 0;
    bool tcp = false;
    std::string phone, a_kid; // where the phone is, and the key it came with
    std::string host;         // the application server
    std::uint16_t port = 0;
    std::uint16_t phone_port = 0; // here, for the phone
    std::string from;             // here, for the application server
    std::uint16_t from_port = 0;
    Relay::Limits least, most, now;
    Relay::Limits total;             // of the application server
    std::string quality, quality_id; // what the network was asked for
    std::int64_t quality_until = 0;
    std::int64_t since = 0, until = 0; // seconds since 1970; 0: no end
    std::string state;                 // ClientConnStatus that the phone said

    nlohmann::json kept() const;
    static Connection read(const nlohmann::json& kept);
};

class Connections {
public:
    struct Settings {
        std::string address;        // as the phones are told it
        std::string server_address; // as the application servers are told it
        std::size_t most = 0;       // connections
        std::size_t most_requests = 0;
        std::chrono::seconds requests_live{0};
        std::chrono::milliseconds pending{0}; // before a phone tries again
        std::chrono::seconds idle{0};         // without data a connection ends; 0: never
    };
    struct Needs {
        // False: the charging system does not grant it. `open` makes the connection.
        std::function<bool(const Connection&, const std::function<bool()>& open)> charge;
        // What is new, a ConnStatusReport. It must not call this object.
        std::function<void(const Connection&, const nlohmann::json& report)> tell;
        // A quality by name for a user. Its ID is empty when the network does not give it.
        struct Ordered {
            std::string id;
            std::int64_t until = 0; // seconds since 1970
        };
        std::function<Ordered(const Connection&, const std::string& quality)> order;
        std::function<Ordered(const Connection&)> order_longer; // the same one
        std::function<void(const std::string& quality_id)> end_order;
    };
    struct Kept {
        nf_config::StateMap& requests;
        nf_config::StateMap& connections;
    };
    // Opens again what was there before; a flow whose port is taken now has ended.
    Connections(Settings settings, Needs needs, Kept kept, Relay& relay, Policies& policies);

    // `wanted` is a TransReq for regular data; gives a TransResp.
    tl::expected<nlohmann::json, Refusal>
    request(const Services& services, const std::string& caller, const nlohmann::json& wanted);

    struct Phone {
        std::string gpsi, address, a_kid;
    };
    struct Failed {
        std::string cause;  // tCauseType of TS 24.543 8.4.2
        std::string why;    // for the log
        bool later = false; // it may try again after the pending time
    };
    tl::expected<Connection, Failed>
    establish(const Services& services, const Phone& phone, const Establishment& wanted);
    void seen(const Phone& phone); // it has called with this key, from there
    bool release(const std::string& gpsi, std::uint16_t flow);
    void said(const std::string& gpsi, const std::string& state); // ClientConnStatus

    std::vector<Connection> all() const;
    std::vector<Connection> of(const std::string& service) const;
    // For a connection that another server of this kind hands over, 9.6.2.1: a request of its
    // application server must be here. The phone comes to the port of the answer.
    tl::expected<Connection, Refusal> take_over(const Services& services, const Connection& from);
    void better_quality(const std::string& id, const std::string& quality);

    // Ends what is over: its time, the time of its policy, its data.
    void look(const Services& services, Clock::time_point now);
    std::chrono::milliseconds pending() const { return settings_.pending; }

private:
    std::optional<nlohmann::json> request_for(const Service& service,
                                              const User& user,
                                              const std::string& host,
                                              std::uint16_t port,
                                              Clock::time_point now) const;
    tl::expected<Connection, Failed> open(Connection made, bool again);
    bool share(Connection& made, const Policies::Together& rules); // with `mutex_`
    void drop(const Connection& old);                              // without `mutex_`
    void keep(const Connection& one);

    const Settings settings_;
    const Needs needs_;
    Relay& relay_;
    Policies& policies_;
    ue_tracking::Resources requests_;
    nf_config::StateMap& state_;
    mutable std::mutex mutex_;
    std::map<std::string, Connection> connections_;
    struct Traffic {
        std::uint64_t octets = 0;
        Clock::time_point last;
    };
    std::map<std::string, Traffic> traffic_; // of `look`
};

nlohmann::json report(const Connection& about, const std::string& event);

} // namespace sealdd
