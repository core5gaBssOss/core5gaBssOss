#include <spdlog/spdlog.h>

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <cstring>
#include <linux/netlink.h>
#include <linux/xfrm.h>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

#include "ipsec.hpp"

namespace pcscf {
namespace {

constexpr std::uint32_t kAllowPriority = 1000;
constexpr std::uint32_t kBlockPriority = 2000; // a lower number is looked at first
constexpr std::size_t kReplayWindow = 32;

struct Ip {
    xfrm_address_t address{};
    std::uint16_t family = AF_INET;
    std::uint8_t bits = 32;
};

Ip parse_ip(const std::string& text) {
    Ip ip;
    if (inet_pton(AF_INET, text.c_str(), &ip.address) == 1) {
        return ip;
    }
    ip = {.family = AF_INET6, .bits = 128};
    if (inet_pton(AF_INET6, text.c_str(), &ip.address) != 1) {
        throw std::runtime_error("not an IP address: " + text);
    }
    return ip;
}

// One netlink request: header, body, attributes.
class Request {
public:
    Request(std::uint16_t type, std::uint16_t flags) : bytes_(sizeof(nlmsghdr)) {
        set(type, flags);
    }
    template <typename Body> Request(std::uint16_t type, std::uint16_t flags, const Body& body) {
        bytes_.resize(sizeof(nlmsghdr));
        append(&body, sizeof body);
        set(type, flags);
    }
    void attribute(std::uint16_t type, const void* data, std::size_t size) {
        const nlattr attribute{.nla_len = static_cast<std::uint16_t>(sizeof(nlattr) + size),
                               .nla_type = type};
        append(&attribute, sizeof attribute);
        append(data, size);
    }
    // xfrm_algo, xfrm_algo_auth or xfrm_algo_aead with its key behind it.
    template <typename Algorithm>
    void algorithm(std::uint16_t type,
                   const char* name,
                   const std::vector<std::uint8_t>& key,
                   unsigned int tag_bits) {
        Algorithm head{};
        std::strncpy(head.alg_name, name, sizeof head.alg_name - 1);
        head.alg_key_len = static_cast<unsigned int>(key.size() * 8);
        if constexpr (requires { head.alg_trunc_len; }) {
            head.alg_trunc_len = tag_bits;
        } else if constexpr (requires { head.alg_icv_len; }) {
            head.alg_icv_len = tag_bits;
        }
        std::vector<std::uint8_t> data(sizeof head + key.size());
        std::memcpy(data.data(), &head, sizeof head);
        std::ranges::copy(key, data.begin() + sizeof head);
        attribute(type, data.data(), data.size());
    }
    std::span<const std::uint8_t> finish(std::uint32_t sequence) {
        header_.nlmsg_len = static_cast<std::uint32_t>(bytes_.size());
        header_.nlmsg_seq = sequence;
        std::memcpy(bytes_.data(), &header_, sizeof header_);
        return bytes_;
    }

private:
    void set(std::uint16_t type, std::uint16_t flags) {
        header_.nlmsg_type = type;
        header_.nlmsg_flags = static_cast<std::uint16_t>(NLM_F_REQUEST | flags);
    }
    void append(const void* data, std::size_t size) {
        const auto at = bytes_.size();
        bytes_.resize(at + ((size + NLMSG_ALIGNTO - 1) & ~std::size_t{NLMSG_ALIGNTO - 1}));
        std::memcpy(bytes_.data() + at, data, size);
    }
    nlmsghdr header_{};
    std::vector<std::uint8_t> bytes_;
};

class Netlink {
public:
    Netlink() : fd_(::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_XFRM)) {
        if (fd_ < 0) {
            throw std::runtime_error(std::string("IPsec: no XFRM socket: ") + std::strerror(errno));
        }
        const timeval timeout{.tv_sec = 5, .tv_usec = 0};
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    }
    ~Netlink() { ::close(fd_); }
    Netlink(const Netlink&) = delete;
    Netlink& operator=(const Netlink&) = delete;

    // 0, or the errno of the kernel.
    int acknowledge(Request& request) {
        return run(request, [](const nlmsghdr&) {});
    }

    template <typename Each> int run(Request& request, Each each) {
        const auto message = request.finish(++sequence_);
        if (::send(fd_, message.data(), message.size(), 0) < 0) {
            return errno;
        }
        alignas(nlmsghdr) std::array<std::uint8_t, 32768> buffer{};
        while (true) {
            const auto size = ::recv(fd_, buffer.data(), buffer.size(), 0);
            if (size < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return errno;
            }
            auto left = static_cast<unsigned int>(size);
            for (auto* m = reinterpret_cast<nlmsghdr*>(buffer.data()); NLMSG_OK(m, left);
                 m = NLMSG_NEXT(m, left)) {
                if (m->nlmsg_seq != sequence_) {
                    continue; // the answer to a request given up
                }
                if (m->nlmsg_type == NLMSG_ERROR) {
                    return -static_cast<const nlmsgerr*>(NLMSG_DATA(m))->error;
                }
                if (m->nlmsg_type == NLMSG_DONE) {
                    return 0;
                }
                each(*m);
            }
        }
    }

private:
    int fd_;
    std::uint32_t sequence_ = 0;
};

xfrm_selector selector(const Address& from, const Address& to) {
    const auto source = parse_ip(from.ip);
    const auto destination = parse_ip(to.ip);
    xfrm_selector out{};
    out.saddr = source.address;
    out.daddr = destination.address;
    out.family = source.family;
    out.prefixlen_s = source.bits;
    out.prefixlen_d = destination.bits;
    out.sport = htons(from.port);
    out.dport = htons(to.port);
    out.sport_mask = from.port == 0 ? 0 : 0xffff;
    out.dport_mask = to.port == 0 ? 0 : 0xffff;
    return out; // proto 0: UDP and TCP share the SA
}

xfrm_lifetime_cfg unlimited() {
    xfrm_lifetime_cfg out{};
    out.soft_byte_limit = out.hard_byte_limit = XFRM_INF;
    out.soft_packet_limit = out.hard_packet_limit = XFRM_INF;
    return out; // the SIP level lifetime decides (TS 33.203 7.1 NOTE 4)
}

void add_algorithms(Request& request, const Algorithms& algorithms, const EspKeys& keys) {
    if (algorithms.encryption.starts_with("aes-gcm")) {
        return request.algorithm<xfrm_algo_aead>(
            XFRMA_ALG_AEAD, "rfc4106(gcm(aes))", keys.encryption, 128);
    }
    if (algorithms.integrity.starts_with("aes-gmac")) {
        return request.algorithm<xfrm_algo_aead>(
            XFRMA_ALG_AEAD, "rfc4543(gcm(aes))", keys.integrity, 128);
    }
    const bool sha1 = algorithms.integrity == "hmac-sha-1-96";
    request.algorithm<xfrm_algo_auth>(XFRMA_ALG_AUTH_TRUNC,
                                      sha1 ? "hmac(sha1)" : "hmac(sha256)",
                                      keys.integrity,
                                      sha1 ? 96 : 128);
    const bool aes = algorithms.encryption == "aes-cbc";
    request.algorithm<xfrm_algo>(
        XFRMA_ALG_CRYPT, aes ? "cbc(aes)" : "ecb(cipher_null)", keys.encryption, 0);
}

class KernelIpsec : public Ipsec {
public:
    KernelIpsec(const std::string& own_ip, const std::vector<std::uint16_t>& ports)
        : own_(parse_ip(own_ip)), ports_(ports) {
        purge();
        for (const auto port : ports) {
            const Address own{.ip = own_ip, .port = port};
            const Address anyone{.ip = own_.family == AF_INET ? "0.0.0.0" : "::", .port = 0};
            block(anyone, own, XFRM_POLICY_IN);
            block(own, anyone, XFRM_POLICY_OUT);
        }
    }
    ~KernelIpsec() override {
        try {
            purge();
        } catch (const std::exception& error) {
            spdlog::warn("pcscf: {}", error.what());
        }
    }
    KernelIpsec(const KernelIpsec&) = delete;
    KernelIpsec& operator=(const KernelIpsec&) = delete;

    bool add(const SecurityAssociation& sa) override {
        const std::scoped_lock lock(mutex_);
        if (const int error = add_state(sa)) {
            spdlog::error("pcscf: IPsec SA refused ({} {}): {}",
                          sa.algorithms.integrity,
                          sa.algorithms.encryption,
                          std::strerror(error));
            return false;
        }
        if (const int error = add_policy(sa)) {
            spdlog::error("pcscf: IPsec policy refused: {}", std::strerror(error));
            delete_state(sa);
            return false;
        }
        return true;
    }

    void remove(const SecurityAssociation& sa) override {
        const std::scoped_lock lock(mutex_);
        delete_policy(selector(sa.from, sa.to), sa.inbound ? XFRM_POLICY_IN : XFRM_POLICY_OUT);
        delete_state(sa);
    }

private:
    int add_state(const SecurityAssociation& sa) {
        const auto from = parse_ip(sa.from.ip);
        const auto to = parse_ip(sa.to.ip);
        xfrm_usersa_info info{};
        info.sel = selector(sa.from, sa.to);
        info.id.daddr = to.address;
        info.id.spi = htonl(sa.spi);
        info.id.proto = IPPROTO_ESP;
        info.saddr = from.address;
        info.lft = unlimited();
        info.family = from.family;
        info.mode = XFRM_MODE_TRANSPORT;
        info.replay_window = kReplayWindow;
        Request request(XFRM_MSG_NEWSA, NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL, info);
        add_algorithms(request, sa.algorithms, sa.keys);
        return netlink_.acknowledge(request);
    }

    int add_policy(const SecurityAssociation& sa) {
        const auto from = parse_ip(sa.from.ip);
        const auto to = parse_ip(sa.to.ip);
        auto info = policy(selector(sa.from, sa.to),
                           sa.inbound ? XFRM_POLICY_IN : XFRM_POLICY_OUT,
                           XFRM_POLICY_ALLOW,
                           kAllowPriority);
        Request request(XFRM_MSG_NEWPOLICY, NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL, info);
        xfrm_user_tmpl required{};
        required.id.daddr = to.address;
        required.id.spi = htonl(sa.spi);
        required.id.proto = IPPROTO_ESP;
        required.family = from.family;
        required.saddr = from.address;
        required.mode = XFRM_MODE_TRANSPORT;
        required.aalgos = required.ealgos = required.calgos = ~0U;
        request.attribute(XFRMA_TMPL, &required, sizeof required);
        return netlink_.acknowledge(request);
    }

    static xfrm_userpolicy_info
    policy(const xfrm_selector& selector, int direction, int action, std::uint32_t priority) {
        xfrm_userpolicy_info out{};
        out.sel = selector;
        out.lft = unlimited();
        out.priority = priority;
        out.dir = static_cast<std::uint8_t>(direction);
        out.action = static_cast<std::uint8_t>(action);
        out.share = XFRM_SHARE_ANY;
        return out;
    }

    void block(const Address& from, const Address& to, int direction) {
        auto any = selector(from, to);
        if (from.port == 0) {
            any.prefixlen_s = 0;
        }
        if (to.port == 0) {
            any.prefixlen_d = 0;
        }
        Request request(XFRM_MSG_NEWPOLICY,
                        NLM_F_ACK | NLM_F_CREATE | NLM_F_EXCL,
                        policy(any, direction, XFRM_POLICY_BLOCK, kBlockPriority));
        if (const int error = netlink_.acknowledge(request)) {
            throw std::runtime_error(
                std::string("IPsec: the protected ports cannot be closed (CAP_NET_ADMIN?): ") +
                std::strerror(error));
        }
    }

    void delete_state(const SecurityAssociation& sa) {
        const auto to = parse_ip(sa.to.ip);
        delete_state(to.address, htonl(sa.spi), to.family);
    }
    void delete_state(const xfrm_address_t& to, __be32 spi, std::uint16_t family) {
        xfrm_usersa_id id{};
        id.daddr = to;
        id.spi = spi;
        id.family = family;
        id.proto = IPPROTO_ESP;
        Request request(XFRM_MSG_DELSA, NLM_F_ACK, id);
        if (const int error = netlink_.acknowledge(request); error != 0 && error != ESRCH) {
            spdlog::warn("pcscf: IPsec SA not removed: {}", std::strerror(error));
        }
    }
    void delete_policy(const xfrm_selector& selector, int direction) {
        xfrm_userpolicy_id id{};
        id.sel = selector;
        id.dir = static_cast<std::uint8_t>(direction);
        Request request(XFRM_MSG_DELPOLICY, NLM_F_ACK, id);
        if (const int error = netlink_.acknowledge(request); error != 0 && error != ENOENT) {
            spdlog::warn("pcscf: IPsec policy not removed: {}", std::strerror(error));
        }
    }

    // Exactly the SAs and policies of our address and ports: the host may have others.
    void purge() {
        const auto ours = [this](const xfrm_selector& s) {
            const auto mine = [this](const xfrm_address_t& address, __be16 port) {
                const std::size_t size = own_.family == AF_INET ? 4 : 16;
                return std::memcmp(&address, &own_.address, size) == 0 &&
                       std::ranges::find(ports_, ntohs(port)) != ports_.end();
            };
            return s.family == own_.family && (mine(s.saddr, s.sport) || mine(s.daddr, s.dport));
        };
        std::vector<xfrm_userpolicy_info> policies;
        std::vector<xfrm_usersa_info> states;
        Request list_policies(XFRM_MSG_GETPOLICY, NLM_F_DUMP);
        Request list_states(XFRM_MSG_GETSA, NLM_F_DUMP);
        int error = netlink_.run(list_policies, [&](const nlmsghdr& m) {
            const auto* info =
                static_cast<const xfrm_userpolicy_info*>(NLMSG_DATA(const_cast<nlmsghdr*>(&m)));
            if (m.nlmsg_type == XFRM_MSG_NEWPOLICY && info->dir <= XFRM_POLICY_OUT &&
                ours(info->sel)) {
                policies.push_back(*info);
            }
        });
        if (error == 0) {
            error = netlink_.run(list_states, [&](const nlmsghdr& m) {
                const auto* info =
                    static_cast<const xfrm_usersa_info*>(NLMSG_DATA(const_cast<nlmsghdr*>(&m)));
                if (m.nlmsg_type == XFRM_MSG_NEWSA && ours(info->sel)) {
                    states.push_back(*info);
                }
            });
        }
        if (error != 0) {
            throw std::runtime_error(
                std::string("IPsec: the kernel does not list its SAs (CAP_NET_ADMIN?): ") +
                std::strerror(error));
        }
        for (const auto& found : policies) {
            delete_policy(found.sel, found.dir);
        }
        for (const auto& found : states) {
            delete_state(found.id.daddr, found.id.spi, found.family);
        }
    }

    std::mutex mutex_;
    Netlink netlink_;
    Ip own_;
    std::vector<std::uint16_t> ports_;
};

} // namespace

std::unique_ptr<Ipsec> make_kernel_ipsec(const std::string& own_ip,
                                         const std::vector<std::uint16_t>& protected_ports) {
    return std::make_unique<KernelIpsec>(own_ip, protected_ports);
}

} // namespace pcscf
