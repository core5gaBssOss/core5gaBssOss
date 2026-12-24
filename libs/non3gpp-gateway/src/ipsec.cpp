#include "non3gpp_gateway/ipsec.hpp"

#include <spdlog/spdlog.h>

#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/udp.h>
#include <linux/xfrm.h>
#include <net/if.h>
#include <stdexcept>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace non3gpp {
namespace {

class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return fd_; }

private:
    int fd_;
};

[[noreturn]] void fail(const std::string& what) {
    throw std::runtime_error(what + ": " + std::strerror(errno));
}

// One netlink request with its attributes.
class Request {
public:
    template <typename Body> Request(std::uint16_t type, std::uint16_t flags, const Body& body) {
        put(nlmsghdr{.nlmsg_len = 0,
                     .nlmsg_type = type,
                     .nlmsg_flags = static_cast<std::uint16_t>(NLM_F_REQUEST | flags),
                     .nlmsg_seq = 0,
                     .nlmsg_pid = 0});
        put(body);
    }
    ~Request() { explicit_bzero(data_.data(), data_.size()); } // it can hold keys
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;

    void attribute(std::uint16_t type, const void* data, std::size_t size) {
        put(rtattr{.rta_len = static_cast<std::uint16_t>(RTA_LENGTH(size)), .rta_type = type});
        append(data, size);
    }
    // An algorithm: a struct that ends in the key.
    template <typename Algorithm>
    void algorithm(std::uint16_t type, Algorithm head, const char* name, ike::View key) {
        std::strncpy(head.alg_name, name, sizeof(head.alg_name) - 1);
        head.alg_key_len = static_cast<unsigned>(key.size() * 8);
        std::vector<std::uint8_t> data(sizeof(head) + key.size());
        std::memcpy(data.data(), &head, sizeof(head));
        if (!key.empty()) {
            std::memcpy(data.data() + sizeof(head), key.data(), key.size());
        }
        attribute(type, data.data(), data.size());
        explicit_bzero(data.data(), data.size());
    }
    std::vector<std::uint8_t>& finish(std::uint32_t sequence) {
        auto* header = reinterpret_cast<nlmsghdr*>(data_.data());
        header->nlmsg_len = static_cast<std::uint32_t>(data_.size());
        header->nlmsg_seq = sequence;
        return data_;
    }

private:
    template <typename T> void put(const T& value) { append(&value, sizeof(value)); }
    void append(const void* data, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(data);
        data_.insert(data_.end(), p, p + size);
        data_.resize(NLMSG_ALIGN(data_.size()));
    }
    std::vector<std::uint8_t> data_;
};

class Netlink {
public:
    explicit Netlink(int protocol) : fd_(::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, protocol)) {
        const timeval timeout{.tv_sec = 5, .tv_usec = 0};
        if (fd_.get() < 0 ||
            ::setsockopt(fd_.get(), SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) {
            fail("netlink socket");
        }
    }
    // The error number of the kernel, 0 when it did it. A message that comes before the
    // acknowledgement is copied to `answer`.
    int send(Request& request, std::vector<std::uint8_t>* answer = nullptr) {
        const auto& data = request.finish(++sequence_);
        if (::send(fd_.get(), data.data(), data.size(), 0) < 0) {
            return errno;
        }
        for (;;) {
            alignas(nlmsghdr) char buffer[8192];
            const auto size = ::recv(fd_.get(), buffer, sizeof(buffer), 0);
            if (size < 0) {
                return errno;
            }
            auto left = static_cast<unsigned>(size);
            for (auto* h = reinterpret_cast<nlmsghdr*>(buffer); NLMSG_OK(h, left);
                 h = NLMSG_NEXT(h, left)) {
                if (h->nlmsg_seq != sequence_) {
                    continue;
                }
                if (h->nlmsg_type == NLMSG_ERROR) {
                    return -static_cast<const nlmsgerr*>(NLMSG_DATA(h))->error;
                }
                if (answer != nullptr) {
                    const auto* p = static_cast<const std::uint8_t*>(NLMSG_DATA(h));
                    answer->assign(p, p + NLMSG_PAYLOAD(h, 0));
                    return 0;
                }
            }
        }
    }

private:
    Fd fd_;
    std::uint32_t sequence_ = 0;
};

constexpr xfrm_lifetime_cfg kNoLimits{.soft_byte_limit = XFRM_INF,
                                      .hard_byte_limit = XFRM_INF,
                                      .soft_packet_limit = XFRM_INF,
                                      .hard_packet_limit = XFRM_INF,
                                      .soft_add_expires_seconds = 0,
                                      .hard_add_expires_seconds = 0,
                                      .soft_use_expires_seconds = 0,
                                      .hard_use_expires_seconds = 0};
constexpr std::uint32_t kPriorityBlockIcmp = 100, kPrioritySa = 1000, kPriorityBlockClear = 10000;

const char* integ_name(std::uint16_t id) {
    return id == ike::kIntegSha256_128   ? "hmac(sha256)"
           : id == ike::kIntegSha384_192 ? "hmac(sha384)"
                                         : "hmac(sha1)";
}

class KernelIpsec : public Ipsec {
public:
    KernelIpsec(const std::string& name, const InnerNetwork& network)
        : xfrm_(NETLINK_XFRM), tun_(::open("/dev/net/tun", O_RDWR | O_CLOEXEC)) {
        for (const auto type : {XFRM_MSG_FLUSHSA, XFRM_MSG_FLUSHPOLICY}) {
            Request flush(type, NLM_F_ACK, xfrm_usersa_flush{.proto = 0});
            if (const int error = xfrm_.send(flush); error != 0 && error != ESRCH) {
                errno = error;
                fail("IPsec of the kernel");
            }
        }
        make_interface(name, network);
        // The kernel would answer the phone's GRE with ICMP when its own GRE module is there.
        policy(XFRM_POLICY_OUT,
               {.source = network.user_plane(0),
                .source_prefix = 28,
                .destination = network.base,
                .destination_prefix = network.prefix,
                .protocol = IPPROTO_ICMP},
               kPriorityBlockIcmp,
               nullptr);
        // Nothing for the inner addresses is taken that did not come through an SA.
        for (const auto dir : {XFRM_POLICY_IN, XFRM_POLICY_FWD}) {
            policy(dir,
                   {.source = 0,
                    .source_prefix = 0,
                    .destination = network.base,
                    .destination_prefix = network.prefix,
                    .protocol = 0},
                   kPriorityBlockClear,
                   nullptr);
        }
    }

    bool add(const ChildSa& sa, const ChildSaKeys& keys) override {
        const int in = state(sa, true, keys.encr_in, keys.integ_in);
        const int out = in == 0 ? state(sa, false, keys.encr_out, keys.integ_out) : 0;
        if (in != 0 || out != 0) {
            spdlog::error("ipsec: the kernel does not take an SA with {}: {}",
                          ike::describe(sa.cipher),
                          std::strerror(in != 0 ? in : out));
            remove(sa);
            return false;
        }
        try {
            policy(XFRM_POLICY_IN, selector(sa, true), kPrioritySa, &sa);
            policy(XFRM_POLICY_OUT, selector(sa, false), kPrioritySa, &sa);
        } catch (const std::exception& e) {
            spdlog::error("ipsec: {}", e.what());
            remove(sa);
            return false;
        }
        return true;
    }

    void remove(const ChildSa& sa) override {
        for (const bool in : {true, false}) {
            xfrm_userpolicy_id id{};
            id.sel = selector_of(selector(sa, in));
            id.dir = in ? XFRM_POLICY_IN : XFRM_POLICY_OUT;
            Request policy(XFRM_MSG_DELPOLICY, NLM_F_ACK, id);
            xfrm_.send(policy);
            Request state(XFRM_MSG_DELSA, NLM_F_ACK, state_id(sa, in));
            xfrm_.send(state);
        }
    }

    std::uint64_t received(const ChildSa& sa) override {
        Request get(XFRM_MSG_GETSA, 0, state_id(sa, true));
        std::vector<std::uint8_t> answer;
        xfrm_usersa_info info{};
        if (xfrm_.send(get, &answer) != 0 || answer.size() < sizeof(info)) {
            return 0;
        }
        std::memcpy(&info, answer.data(), sizeof(info));
        return info.curlft.packets;
    }

private:
    struct Selector {
        std::uint32_t source, source_prefix, destination, destination_prefix;
        std::uint8_t protocol;
    };
    static Selector selector(const ChildSa& sa, bool in) {
        return {.source = in ? sa.inner_phone : sa.inner_gateway,
                .source_prefix = 32,
                .destination = in ? sa.inner_gateway : sa.inner_phone,
                .destination_prefix = 32,
                .protocol = 0};
    }
    static xfrm_selector selector_of(const Selector& s) {
        xfrm_selector out{};
        out.family = AF_INET;
        out.saddr.a4 = htonl(s.source);
        out.prefixlen_s = static_cast<std::uint8_t>(s.source_prefix);
        out.daddr.a4 = htonl(s.destination);
        out.prefixlen_d = static_cast<std::uint8_t>(s.destination_prefix);
        out.proto = s.protocol;
        return out;
    }
    static xfrm_usersa_id state_id(const ChildSa& sa, bool in) {
        xfrm_usersa_id out{};
        out.daddr.a4 = htonl(in ? sa.outer_gateway : sa.outer_phone);
        out.spi = htonl(in ? sa.spi_in : sa.spi_out);
        out.family = AF_INET;
        out.proto = IPPROTO_ESP;
        return out;
    }

    int state(const ChildSa& sa, bool in, ike::View encr, ike::View integ) {
        xfrm_usersa_info info{};
        info.sel.family = AF_INET;
        info.id.daddr.a4 = htonl(in ? sa.outer_gateway : sa.outer_phone);
        info.id.spi = htonl(in ? sa.spi_in : sa.spi_out);
        info.id.proto = IPPROTO_ESP;
        info.saddr.a4 = htonl(in ? sa.outer_phone : sa.outer_gateway);
        info.lft = kNoLimits;
        info.reqid = sa.reqid;
        info.family = AF_INET;
        info.mode = XFRM_MODE_TUNNEL;
        Request request(XFRM_MSG_NEWSA, NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL, info);
        if (sa.cipher.aead()) {
            xfrm_algo_aead head{};
            head.alg_icv_len = 128;
            request.algorithm(XFRMA_ALG_AEAD, head, "rfc4106(gcm(aes))", encr);
        } else {
            request.algorithm(XFRMA_ALG_CRYPT,
                              xfrm_algo{},
                              sa.cipher.encr == ike::kEncrNull ? "ecb(cipher_null)" : "cbc(aes)",
                              encr);
            xfrm_algo_auth head{};
            head.alg_trunc_len = static_cast<unsigned>(sa.cipher.icv_size() * 8);
            request.algorithm(XFRMA_ALG_AUTH_TRUNC, head, integ_name(sa.cipher.integ), integ);
        }
        if (in) {
            // A window of 2048 packets: the 32 of the base structure lose packets that a fast
            // access network delivers a little out of order.
            constexpr std::uint32_t kWords = 64;
            alignas(xfrm_replay_state_esn)
                std::array<std::uint8_t, sizeof(xfrm_replay_state_esn) + kWords * 4>
                    replay{};
            xfrm_replay_state_esn head{};
            head.bmp_len = kWords;
            head.replay_window = kWords * 32;
            std::memcpy(replay.data(), &head, sizeof(head));
            request.attribute(XFRMA_REPLAY_ESN_VAL, replay.data(), replay.size());
        }
        if (sa.nat_port_phone != 0) { // RFC 3948
            xfrm_encap_tmpl encap{};
            encap.encap_type = UDP_ENCAP_ESPINUDP;
            encap.encap_sport = htons(in ? sa.nat_port_phone : sa.nat_port_gateway);
            encap.encap_dport = htons(in ? sa.nat_port_gateway : sa.nat_port_phone);
            request.attribute(XFRMA_ENCAP, &encap, sizeof(encap));
        }
        return xfrm_.send(request);
    }

    void policy(std::uint8_t direction,
                const Selector& selector,
                std::uint32_t priority,
                const ChildSa* sa) { // without an SA such packets are dropped
        xfrm_userpolicy_info info{};
        info.sel = selector_of(selector);
        info.lft = kNoLimits;
        info.priority = priority;
        info.dir = direction;
        info.action = sa ? XFRM_POLICY_ALLOW : XFRM_POLICY_BLOCK;
        Request request(XFRM_MSG_UPDPOLICY, NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE, info);
        if (sa != nullptr) {
            const bool in = direction == XFRM_POLICY_IN;
            xfrm_user_tmpl tmpl{};
            tmpl.id.daddr.a4 = htonl(in ? sa->outer_gateway : sa->outer_phone);
            tmpl.id.proto = IPPROTO_ESP;
            tmpl.saddr.a4 = htonl(in ? sa->outer_phone : sa->outer_gateway);
            tmpl.family = AF_INET;
            tmpl.reqid = sa->reqid;
            tmpl.mode = XFRM_MODE_TUNNEL;
            tmpl.aalgos = tmpl.ealgos = tmpl.calgos = ~std::uint32_t{0};
            request.attribute(XFRMA_TMPL, &tmpl, sizeof(tmpl));
        }
        if (const int error = xfrm_.send(request); error != 0) {
            errno = error;
            fail("IPsec policy");
        }
    }

    void make_interface(const std::string& name, const InnerNetwork& network) {
        ifreq request{};
        std::strncpy(request.ifr_name, name.c_str(), IFNAMSIZ - 1);
        request.ifr_flags = IFF_TUN | IFF_NO_PI;
        if (tun_.get() < 0 || ::ioctl(tun_.get(), TUNSETIFF, &request) != 0) {
            fail("interface " + name);
        }
        Netlink route(NETLINK_ROUTE);
        const auto index = static_cast<int>(::if_nametoindex(request.ifr_name));
        ifinfomsg up{};
        up.ifi_index = index;
        up.ifi_flags = up.ifi_change = IFF_UP;
        Request link(RTM_NEWLINK, NLM_F_ACK, up);
        if (const int error = route.send(link); error != 0) {
            errno = error;
            fail("interface " + name);
        }
        const auto address = [&](std::uint32_t ip, unsigned prefix) {
            ifaddrmsg body{};
            body.ifa_family = AF_INET;
            body.ifa_prefixlen = static_cast<std::uint8_t>(prefix);
            body.ifa_index = static_cast<unsigned>(index);
            const auto value = htonl(ip);
            Request add(RTM_NEWADDR, NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE, body);
            add.attribute(IFA_LOCAL, &value, sizeof(value));
            add.attribute(IFA_ADDRESS, &value, sizeof(value));
            if (const int error = route.send(add); error != 0) {
                errno = error;
                fail("address " + ipv4_text(ip) + " on " + name);
            }
        };
        address(network.nas(), network.prefix);
        for (std::uint8_t session = 1; session <= 15; ++session) {
            address(network.user_plane(session), 32);
        }
    }

    Netlink xfrm_;
    Fd tun_;
};

} // namespace

std::uint32_t parse_ipv4(const std::string& text) {
    in_addr out{};
    if (::inet_pton(AF_INET, text.c_str(), &out) != 1) {
        throw std::invalid_argument("not an IPv4 address: \"" + text + "\"");
    }
    return ntohl(out.s_addr);
}
std::string ipv4_text(std::uint32_t address) {
    const in_addr in{.s_addr = htonl(address)};
    char out[INET_ADDRSTRLEN];
    return ::inet_ntop(AF_INET, &in, out, sizeof(out));
}

InnerNetwork::InnerNetwork(const std::string& cidr) {
    const auto slash = cidr.find('/');
    const auto text = slash == std::string::npos ? "" : cidr.substr(slash + 1);
    if (text.empty() || text.size() > 2 ||
        text.find_first_not_of("0123456789") != std::string::npos) {
        throw std::invalid_argument("not an IPv4 network: \"" + cidr + "\"");
    }
    prefix = static_cast<unsigned>(std::stoul(text));
    if (prefix < 8 || prefix > 26) {
        throw std::invalid_argument("the network for the phones has to be a /8 to a /26: " + cidr);
    }
    base = parse_ipv4(cidr.substr(0, slash));
    if ((base & ~mask()) != 0) {
        throw std::invalid_argument("not the first address of the network: " + cidr);
    }
}

std::unique_ptr<Ipsec> kernel_ipsec(const std::string& name, const InnerNetwork& network) {
    return std::make_unique<KernelIpsec>(name, network);
}

} // namespace non3gpp
