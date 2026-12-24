#include "datapath.hpp"

#include <arpa/inet.h> // htons
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <fcntl.h>
#include <linux/if.h>        // struct ifreq, IFNAMSIZ
#include <linux/if_link.h>   // XDP_FLAGS_SKB_MODE
#include <linux/if_tun.h>    // IFF_TUN/IFF_NO_PI, TUNSETIFF
#include <linux/sock_diag.h> // SK_MEMINFO_DROPS
#include <netinet/in.h>      // sockaddr_in
#include <poll.h>
#include <sched.h>
#include <sys/capability.h> // libcap -- CAP_NET_ADMIN and cap_set_flag/cap_set_proc
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "datapath_internal.hpp"
#include "downlink.hpp"
#include "measurements.hpp"
#include "n6_config.hpp"
#include "rate_limiter.hpp"
#include "uplink.hpp"
#include "usage_meter.hpp"

// Deliberately NOT including <net/if.h>: glibc's <net/if.h> and the kernel's <linux/if.h> (which
// <linux/if_tun.h> above already needs for IFF_TUN/struct ifreq) both define struct ifreq/ifmap/
// ifconf and the IFF_* flags -- a well-known, unavoidable conflict when both are included in the
// same translation unit. if_nametoindex() is glibc's own function (from <net/if.h>) but has a
// stable, simple C signature -- declared directly here rather than pulling in the conflicting
// header just for one prototype.
extern "C" unsigned int if_nametoindex(const char* ifname);

#include <spdlog/spdlog.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <span>
#include <thread>
#include <vector>

#ifndef GTPU_BPF_OBJ_PATH
#error "GTPU_BPF_OBJ_PATH must be defined by CMake (see nfs/upf/CMakeLists.txt)"
#endif

namespace upf {

namespace {
constexpr const char* kN3Iface = "upf-n3";
constexpr const char* kN3PeerIface = "upf-n3-peer";
// kN3PeerIface only exists because no real gNB/N3 traffic reaches this UPF yet (see this
// project's disclosed NGAP PDU Session Resource Setup gap) -- it's a same-host stand-in so
// Stage 4 has *something* to inject real GTP-U test packets from/to. It is moved into its own
// network namespace below rather than left in the same namespace as kN3Iface: with both veth
// ends in one namespace, the kernel ends up with two `proto kernel scope link` routes for the
// exact same /30 (one per interface), which real live testing showed silently breaks ARP replies
// for the address on kN3Iface (request observed arriving on the wire via tcpdump, no reply ever
// generated -- not an XDP-program-logic issue, ruled out by reproducing the same failure with the
// XDP program fully detached). Moving kN3PeerIface into its own namespace is the standard fix for
// exactly this class of problem (the same reason container/veth setups always put at least one
// end in a separate namespace) and structurally removes the ambiguity rather than working around
// a symptom. See docs/DECISIONS.md ADR-0043's live-testing update.
// ADR-0874: the namespace has no name. `ip netns add` mounts below /run/netns, which Docker's
// standard AppArmor profile refuses; a namespace held by a file descriptor needs no mount, and the
// kernel removes it when the UPF ends, however it ends.
constexpr const char* kTunIface = "upf-tun0";

// Creates a real TUN device via the standard /dev/net/tun + TUNSETIFF ioctl -- not a shell-out,
// since this project needs the resulting fd directly for write() (a shell-out to `ip tuntap add`
// would still require a second, separate open() to get a usable fd). Returns -1 on failure.
int create_tun_device(const char* name) {
    const int fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0) {
        spdlog::error("upf-datapath: open(/dev/net/tun) failed: {}", std::strerror(errno));
        return -1;
    }
    struct ifreq ifr {};
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI; // no protocol-info prefix -- raw IP packets only
    std::strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) {
        spdlog::error("upf-datapath: TUNSETIFF failed for {}: {}", name, std::strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

// Real interface/address setup delegated to iproute2 (`ip`) via a shell-out, rather than
// hand-written netlink code -- a disclosed, deliberate simplification (netlink socket/message
// construction is a substantial separate scope this stage doesn't need to justify a real
// datapath's correctness). Returns false on any non-zero exit status.
//
// Real bugs found and fixed via live testing (ADR-0043's own disclosed "not yet live-verified"
// gap, closed once privileges were actually granted and live testing became possible):
//
// Bug 1: `setcap ...+eip` on this binary puts CAP_NET_ADMIN in this process's own effective/
// permitted sets after exec, but a child process spawned via popen()/fork()+exec() does NOT
// automatically inherit capabilities beyond what's already on ITS OWN executable file --
// `/bin/ip` has no file capabilities of its own, so a plain popen("ip ...") call runs
// unprivileged. Confirmed for real: running the exact same `ip link add` command manually,
// unprivileged, produced the exact "RTNETLINK answers: Operation not permitted" this code then
// hit. The standard fix is Linux ambient capabilities (`man 7 capabilities`): a capability raised
// into the ambient set is inherited by child processes across exec().
//
// Bug 2 (found immediately after fixing bug 1): raising a capability into the ambient set
// requires it to already be in BOTH the process's permitted AND inheritable sets -- but per
// execve(2)'s real capability-transition rules, a new process's inheritable set is inherited from
// its PARENT's inheritable set, not populated from the file's inheritable bits the way permitted
// is. This process's parent (whatever shell launched it) has an empty inheritable set, so despite
// `getcap` showing `cap_net_admin,...=eip` on the binary FILE, this process's own inheritable set
// starts empty, and the ambient-raise failed with a second real, confirmed EPERM. The fix:
// explicitly move CAP_NET_ADMIN from this process's permitted set into its own inheritable set
// first (a process is always allowed to do this for a capability it already holds), via libcap's
// cap_set_flag/cap_set_proc, before attempting the ambient raise.
// Also raises CAP_SYS_ADMIN and CAP_DAC_OVERRIDE (not just CAP_NET_ADMIN): moving kN3PeerIface into
// another network namespace needs CAP_SYS_ADMIN there (confirmed via a real EPERM hit when this
// only raised CAP_NET_ADMIN).
bool ensure_datapath_caps_ambient() {
    static bool done = false;
    if (done) {
        return true;
    }
    cap_t caps = cap_get_proc();
    if (caps == nullptr) {
        spdlog::error("upf-datapath: cap_get_proc failed: {}", std::strerror(errno));
        return false;
    }
    cap_value_t cap_list[] = {CAP_NET_ADMIN, CAP_SYS_ADMIN, CAP_DAC_OVERRIDE};
    const bool set_ok =
        cap_set_flag(caps, CAP_INHERITABLE, 3, cap_list, CAP_SET) == 0 && cap_set_proc(caps) == 0;
    cap_free(caps);
    if (!set_ok) {
        spdlog::error("upf-datapath: failed to add CAP_NET_ADMIN/CAP_SYS_ADMIN/CAP_DAC_OVERRIDE "
                      "to the inheritable set: {}",
                      std::strerror(errno));
        return false;
    }
    for (const cap_value_t cap : cap_list) {
        if (prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_RAISE, cap, 0, 0) != 0) {
            spdlog::error("upf-datapath: prctl(PR_CAP_AMBIENT_RAISE, {}) failed: {}",
                          static_cast<int>(cap),
                          std::strerror(errno));
            return false;
        }
    }
    done = true;
    return true;
}

bool run_ip_command(const std::string& args) {
    if (!ensure_datapath_caps_ambient()) {
        spdlog::warn("upf-datapath: 'ip {}' will likely fail without ambient capabilities", args);
    }
    const std::string cmd = "ip " + args + " 2>&1";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (pipe == nullptr) {
        spdlog::error("upf-datapath: popen('ip {}') failed: {}", args, std::strerror(errno));
        return false;
    }
    std::string output;
    char buf[256];
    while (fgets(buf, sizeof(buf), pipe) != nullptr) {
        output += buf;
    }
    const int rc = pclose(pipe);
    if (rc != 0) {
        spdlog::error("upf-datapath: 'ip {}' failed (exit {}): {}", args, rc, output);
        return false;
    }
    return true;
}

// A new, empty network namespace, held by the returned descriptor (-1 on failure). Children
// inherit it, so that `ip` can name it /proc/self/fd/<n>. unshare() concerns the thread only.
int create_network_namespace() {
    int fd = -1;
    std::jthread([&fd] {
        if (unshare(CLONE_NEWNET) != 0) {
            spdlog::error("upf-datapath: unshare(CLONE_NEWNET) failed: {}", std::strerror(errno));
            return;
        }
        fd = open("/proc/thread-self/ns/net", O_RDONLY); // without O_CLOEXEC, see above
        if (fd < 0) {
            spdlog::error("upf-datapath: open(/proc/thread-self/ns/net) failed: {}",
                          std::strerror(errno));
        }
    }).join();
    return fd;
}

// run_ip_command() inside the network namespace `netns_fd`.
bool run_ip_command_in(int netns_fd, const std::string& args) {
    bool ok = false;
    std::jthread([&] {
        if (setns(netns_fd, CLONE_NEWNET) != 0) {
            spdlog::error("upf-datapath: setns failed: {}", std::strerror(errno));
            return;
        }
        ok = run_ip_command(args);
    }).join();
    return ok;
}

using upf::detail::TpduRecord;

// Mirrors nfs/upf/bpf/gtpu_decap.bpf.c's struct urr_state exactly -- same field order/packing
// requirement as TpduRecord above, since this is written directly into the BPF map's memory via
// bpf_map_update_elem.
struct UrrState {
    std::uint64_t volume_threshold;
    std::uint64_t volume_quota;
    std::uint64_t total_octets;
    std::uint8_t threshold_reported;
    std::uint8_t quota_reported;
} __attribute__((packed));

// Mirrors nfs/upf/bpf/gtpu_decap.bpf.c's struct usage_report_event exactly.
struct UsageReportEventRecord {
    std::uint32_t teid;
    std::uint64_t total_octets;
    std::uint8_t quota_exhausted;
} __attribute__((packed));

// ADR-0071: mirrors nfs/upf/bpf/gtpu_decap.bpf.c's struct qer_state exactly.
struct QerState {
    std::uint8_t ul_gate_closed;
    std::uint8_t dl_gate_closed;
    std::uint32_t mbr_ul_kbps;
    std::uint64_t bucket_bytes;
    std::uint64_t last_refill_ns;
} __attribute__((packed));

} // namespace

// ADR-0484 (LI stage 4): declared in datapath_internal.hpp, not the anonymous namespace above,
// specifically so a unit test can call these directly without linking a real eBPF program.
namespace detail {

std::array<std::uint8_t, 8> reconstruct_gtpu_header(std::uint32_t teid, std::uint16_t tpdu_len) {
    std::array<std::uint8_t, 8> hdr{};
    hdr[0] = 0x30; // version=1 (bits 7-5), PT=1 (bit 4), spare/E/S/PN=0
    hdr[1] = 255;  // G-PDU (TS 29.281 Table 6.1-1)
    hdr[2] = static_cast<std::uint8_t>(tpdu_len >> 8);
    hdr[3] = static_cast<std::uint8_t>(tpdu_len & 0xFF);
    hdr[4] = static_cast<std::uint8_t>(teid >> 24);
    hdr[5] = static_cast<std::uint8_t>(teid >> 16);
    hdr[6] = static_cast<std::uint8_t>(teid >> 8);
    hdr[7] = static_cast<std::uint8_t>(teid & 0xFF);
    return hdr;
}

bool process_tpdu_record(const TpduRecord& rec,
                         std::size_t data_sz,
                         int tun_fd,
                         const Datapath::PacketHandler& on_packet) {
    if (data_sz < sizeof(TpduRecord)) {
        spdlog::warn("upf-datapath: ring buffer sample too small ({} bytes), ignoring", data_sz);
        return false;
    }
    const std::size_t tpdu_len = rec.length;
    if (tpdu_len > sizeof(rec.data)) {
        spdlog::warn("upf-datapath: ring buffer record claims implausible length {}, ignoring",
                     tpdu_len);
        return false;
    }
    const ssize_t written = write(tun_fd, rec.data, tpdu_len);
    const bool delivered = written >= 0 && static_cast<std::size_t>(written) == tpdu_len;
    if (!delivered) {
        spdlog::warn("upf-datapath: short/failed write of decapsulated T-PDU ({} bytes) to {}: {}",
                     tpdu_len,
                     kTunIface,
                     std::strerror(errno));
    } else {
        spdlog::info(
            "upf-datapath: delivered decapsulated T-PDU ({} bytes) to {}", tpdu_len, kTunIface);
    }

    // ADR-0484 (LI stage 4): feed the CC-POI the real GTP-U packet regardless of TUN delivery
    // outcome -- interception is independent of whether the DN-facing write succeeded, same as a
    // real tap would be.
    if (on_packet) {
        const auto header = reconstruct_gtpu_header(rec.teid, rec.length);
        std::vector<std::uint8_t> gtpu_packet;
        gtpu_packet.reserve(header.size() + tpdu_len);
        gtpu_packet.insert(gtpu_packet.end(), header.begin(), header.end());
        gtpu_packet.insert(gtpu_packet.end(), rec.data, rec.data + tpdu_len);
        on_packet(rec.teid, std::span<const std::uint8_t>(gtpu_packet));
    }
    return delivered;
}

} // namespace detail

struct Datapath::Impl {
    bpf_object* obj = nullptr;
    ring_buffer* rb = nullptr;
    int tun_fd = -1;
    int n3_peer_netns_fd = -1; // the network namespace of kN3PeerIface
    int teid_map_fd = -1;
    int urr_map_fd = -1;
    int qer_map_fd = -1; // ADR-0071
    int n3_ifindex = 0;
    std::thread poll_thread;
    bool stop_polling = false;
    UsageReportHandler on_usage_report;
    PacketHandler on_packet; // ADR-0484
    // ADR-0645: userspace downlink, N6 (TUN) to N3 (UDP 2152).
    downlink::RuleTable downlink_rules;
    // ADR-0646: the downlink count and the both-directions threshold/quota decision.
    usage::Meter usage_meter;
    sdf::Classifier sdf;                       // ADR-0745: SDF PDRs inside a session
    SdfUsageReportHandler on_sdf_usage_report; // ADR-0745
    int n3_udp_fd = -1;
    std::thread downlink_thread;
    std::atomic<bool> stop_downlink{false};
    int wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); // ADR-0863
    DownlinkDataHandler on_downlink_data;
    void wake_downlink() const {
        const std::uint64_t one = 1;
        static_cast<void>(write(wake_fd, &one, sizeof(one)));
    }
    // ADR-0647: userspace N3 uplink, UDP 2152 on the advertised address to the TUN device.
    uplink::SessionTable uplink_sessions;
    n9::Table n9_sessions;          // ADR-0878
    n9::Table n4u_sessions;         // ADR-0881: tunnels to and from the SMF
    n9::ForwardingTable forwarding; // ADR-0882
    RateLimiter session_ambr;       // ADR-0846: both userspace paths
    // ADR-0654: TS 28.552 5.4.1.1-5.4.1.4 and 5.4.2.1-5.4.2.2, counted on these threads.
    meas::Counters measurements;
    int n3_rx_fd = -1;
    std::thread uplink_thread;
    std::atomic<bool> stop_uplink{false};

    // Reads G-PDUs from the N3 socket until stop_uplink is set (bounded poll(), as the downlink).
    void run_uplink() {
        std::vector<std::uint8_t> buf(65535);
        uplink::Message msg;
        while (!stop_uplink.load()) {
            pollfd pfd{n3_rx_fd, POLLIN, 0};
            const int ready = poll(&pfd, 1, 200);
            if (ready <= 0 || (pfd.revents & POLLIN) == 0) {
                continue;
            }
            sockaddr_in from{};
            socklen_t from_len = sizeof(from);
            const ssize_t n = recvfrom(
                n3_rx_fd, buf.data(), buf.size(), 0, reinterpret_cast<sockaddr*>(&from), &from_len);
            if (n <= 0) {
                continue;
            }
            const auto under_way = sdf.packets().begin(PacketsUnderWay::Path::Uplink);
            const std::span<const std::uint8_t> datagram(buf.data(), static_cast<std::size_t>(n));
            const auto outcome = uplink_sessions.route(datagram, msg);
            if (outcome == uplink::Outcome::UnknownTeid &&
                (from_anchor(datagram, msg) || from_smf(datagram, msg))) {
                continue; // ADR-0878, ADR-0881: N9 or N4-u, not N3
            }
            if (outcome == uplink::Outcome::UnknownTeid ||
                (outcome == uplink::Outcome::NotGpdu && msg.type == uplink::kEndMarker)) {
                if (const auto target = forwarding.target_of(msg.teid); target.has_value()) {
                    static_cast<void>(send_gtpu(
                        target->ipv4, pfcp_core::gtpu::with_teid(datagram, msg, target->teid)));
                    continue; // ADR-0882
                }
            }
            if (meas::counts_as_n3_data_pdu(outcome)) {
                // TS 28.552 5.4.1.1/5.4.1.3: the GTP-U message, header to the end of the T-PDU.
                measurements.n3_received(msg.end);
            }
            if (outcome == uplink::Outcome::EchoRequest) {
                // TS 29.281 7.2.1 "shall reply"; 4.4.2.2: from the request's destination port
                // (this socket, 2152) to its source port.
                const auto response = uplink::echo_response(*msg.sequence);
                sendto(n3_rx_fd,
                       response.data(),
                       response.size(),
                       0,
                       reinterpret_cast<const sockaddr*>(&from),
                       from_len);
                continue;
            }
            if (outcome != uplink::Outcome::Forwarded) {
                spdlog::debug("upf-datapath: N3 datagram of {} octets not forwarded ({})",
                              n,
                              static_cast<int>(outcome));
                continue;
            }
            const auto tpdu = datagram.subspan(msg.payload_offset, msg.end - msg.payload_offset);
            // ADR-0745: a closed SDF QER uplink gate (TS 29.244 8.2.7) drops it, uncounted.
            const auto sdf_match = sdf.classify(msg.teid, tpdu, /*uplink=*/true);
            if (sdf_match.has_value() && sdf_match->gate_closed) {
                continue;
            }
            if (const auto smf = smf_for(msg.teid, sdf_match); smf.has_value()) {
                static_cast<void>(send_to_anchor(*smf, msg.qfi.value_or(0), tpdu));
                continue; // ADR-0881: signalling to the SMF, uncounted
            }
            if (!sdf.from_ue(msg.teid, tpdu)) {
                continue; // ADR-0881: matches no PDR
            }
            if (over_bit_rate(msg.teid, RateLimiter::Direction::Uplink, sdf_match, tpdu.size())) {
                continue; // over the flow's MBR or the UL Session-AMBR; dropped, not counted
            }
            const auto anchor = anchor_for(msg.teid, sdf_match);
            const ssize_t written = anchor.has_value()
                                        ? send_to_anchor(*anchor, msg.qfi.value_or(0), tpdu)
                                        : write(tun_fd, tpdu.data(), tpdu.size());
            // The CC-POI gets the G-PDU as received, header and extension headers included
            // (X3 payload format "GTP-U message", ADR-0484), whether or not N6 delivery worked.
            if (on_packet) {
                on_packet(msg.teid, datagram.first(msg.end));
            }
            if (written < 0 || static_cast<std::size_t>(written) != tpdu.size()) {
                spdlog::warn("upf-datapath: short/failed write of N3 uplink T-PDU ({} octets) to "
                             "{}: {}",
                             tpdu.size(),
                             kTunIface,
                             std::strerror(errno));
                continue;
            }
            if (!anchor.has_value()) {
                measurements.n6_sent(tpdu.size()); // TS 28.552 5.4.2.2, N6 outgoing
            }
            // ADR-0646/0647: a T-PDU forwarded to N6 counts toward the session's URR -- or, when
            // it matches an SDF PDR with a URR (ADR-0745), toward that URR instead.
            if (sdf_match.has_value() && sdf_match->urr_id.has_value()) {
                report_sdf(
                    msg.teid,
                    sdf.count(msg.teid, *sdf_match->urr_id, true, tpdu.size(), /*kernel=*/false));
            } else if (usage_meter.add_uplink(msg.teid, tpdu.size())) {
                report_if_crossed(msg.teid);
            }
        }
    }

    // ADR-0878: the anchor UPF this uplink packet goes to, or none when it leaves here: the
    // packet's rule has the FAR to the anchor, or another one.
    std::optional<n9::Anchor> anchor_for(std::uint32_t teid,
                                         const std::optional<sdf::Match>& sdf_match) const {
        auto anchor = n9_sessions.anchor(teid);
        if (anchor.has_value() && sdf_match.has_value() && sdf_match->far_id != anchor->far_id) {
            return std::nullopt;
        }
        return anchor;
    }

    // ADR-0881: the SMF's end of N4-u, when that is where this uplink packet's rule sends it.
    std::optional<n9::Anchor> smf_for(std::uint32_t teid,
                                      const std::optional<sdf::Match>& sdf_match) const {
        if (!sdf_match.has_value() || !sdf_match->far_id.has_value()) {
            return std::nullopt;
        }
        const auto smf = n4u_sessions.anchor(teid);
        return smf.has_value() && smf->far_id == *sdf_match->far_id ? smf : std::nullopt;
    }

    // Returns the octets of `tpdu` sent, as write() does.
    ssize_t send_to_anchor(const n9::Anchor& anchor,
                           std::uint8_t qfi,
                           std::span<const std::uint8_t> tpdu) const {
        return send_gtpu(anchor.ipv4,
                         downlink::encapsulate(anchor.teid, qfi, tpdu, /*uplink=*/true))
                   ? static_cast<ssize_t>(tpdu.size())
                   : -1;
    }

    bool send_gtpu(const std::array<std::uint8_t, 4>& ipv4,
                   const std::vector<std::uint8_t>& gtpu) const {
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(downlink::kGtpuPort);
        std::memcpy(&to.sin_addr.s_addr, ipv4.data(), 4); // already network order
        return sendto(n3_udp_fd,
                      gtpu.data(),
                      gtpu.size(),
                      0,
                      reinterpret_cast<const sockaddr*>(&to),
                      sizeof(to)) >= 0;
    }

    // ADR-0878: a downlink packet from the anchor UPF. It takes the way of one from N6, so it waits
    // for an idle UE in the same queue. False when the TEID is not one of N9.
    bool from_anchor(std::span<const std::uint8_t> datagram, const uplink::Message& msg) {
        const auto session = n9_sessions.session_of(msg.teid);
        if (!session.has_value()) {
            return false;
        }
        const auto packet = datagram.subspan(msg.payload_offset, msg.end - msg.payload_offset);
        std::optional<downlink::Forward> fwd;
        const auto outcome = downlink_rules.route(packet, fwd);
        if ((outcome != downlink::Outcome::Forwarded && outcome != downlink::Outcome::Buffering) ||
            fwd->session_teid != *session) {
            spdlog::debug("upf-datapath: N9 packet of {} octets not forwarded ({})",
                          packet.size(),
                          static_cast<int>(outcome));
            return true;
        }
        fwd->from_anchor = true;
        if (msg.dl_qfi.has_value() && *msg.dl_qfi != fwd->qfi) {
            fwd->qfi = *msg.dl_qfi;
            fwd->gtpu = downlink::encapsulate(fwd->gnb_teid, fwd->qfi, packet);
        }
        send_downlink(*fwd, packet, outcome == downlink::Outcome::Buffering);
        return true;
    }

    // ADR-0881: a packet for the UE from the SMF (TS 29.244 5.3.1, a Router Advertisement). False
    // when the TEID is not one of N4-u.
    bool from_smf(std::span<const std::uint8_t> datagram, const uplink::Message& msg) {
        const auto session = n4u_sessions.session_of(msg.teid);
        if (!session.has_value()) {
            return false;
        }
        const auto packet = datagram.subspan(msg.payload_offset, msg.end - msg.payload_offset);
        std::optional<downlink::Forward> fwd;
        const auto outcome = downlink_rules.route_session(*session, packet, fwd);
        if (outcome != downlink::Outcome::Forwarded && outcome != downlink::Outcome::Buffering) {
            spdlog::debug("upf-datapath: N4-u packet of {} octets not forwarded ({})",
                          packet.size(),
                          static_cast<int>(outcome));
            return true;
        }
        fwd->from_smf = true;
        send_downlink(*fwd, packet, outcome == downlink::Outcome::Buffering);
        return true;
    }

    // Whether a Maximum Bitrate drops this packet: that of its flow's QER (ADR-0879), or the
    // session QER's (ADR-0846), which does not apply to a GBR flow, one with only a QER of its own
    // (TS 23.501 5.7.2.6).
    bool over_bit_rate(std::uint32_t teid,
                       RateLimiter::Direction direction,
                       const std::optional<sdf::Match>& sdf_match,
                       std::uint64_t octets) {
        if (over_flow_mbr(teid, direction, sdf_match, octets)) {
            return true;
        }
        if (sdf_match.has_value() && sdf_match->own_qer) {
            return false;
        }
        return !session_ambr.allow(teid, direction, octets, now_ns());
    }

    bool over_flow_mbr(std::uint32_t teid,
                       RateLimiter::Direction direction,
                       const std::optional<sdf::Match>& sdf_match,
                       std::uint64_t octets) {
        return sdf_match.has_value() && sdf_match->qer_id.has_value() &&
               !sdf.within_mbr(teid,
                               *sdf_match->qer_id,
                               direction == RateLimiter::Direction::Uplink,
                               octets,
                               now_ns());
    }

    static std::uint64_t now_ns() {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    }

    static std::uint64_t now_ms() {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    }

    // Reads the TUN device until stop_downlink is set. poll() with a bounded timeout so the
    // destructor's join returns; a packet the rule table does not forward is dropped.
    void run_downlink() {
        std::vector<std::uint8_t> buf(65535);
        std::vector<std::uint8_t> released;
        std::optional<downlink::Forward> fwd;
        std::uint64_t expired_ms = now_ms();
        while (!stop_downlink.load()) {
            // ADR-0863: wake_fd is written when a session forwards again.
            std::array<pollfd, 2> pfds{{{tun_fd, POLLIN, 0}, {wake_fd, POLLIN, 0}}};
            const int ready = poll(pfds.data(), pfds.size(), 200);
            const auto now = now_ms();
            if (now - expired_ms >= 1000) {
                downlink_rules.expire(now);
                expired_ms = now;
            }
            if (ready <= 0) {
                continue;
            }
            if ((pfds[1].revents & POLLIN) != 0) {
                std::uint64_t count = 0;
                static_cast<void>(read(wake_fd, &count, sizeof(count)));
                // ADR-0882: from this thread, so behind the last packet from N6 on the old tunnel.
                while (const auto old = downlink_rules.next_end_marker()) {
                    static_cast<void>(send_gtpu(old->ipv4, pfcp_core::gtpu::end_marker(old->teid)));
                }
                downlink::Forward next;
                while (!stop_downlink.load() &&
                       downlink_rules.next_released(released, next, now_ms())) {
                    const auto under_way = sdf.packets().begin(PacketsUnderWay::Path::Downlink);
                    send_downlink(next, released, /*buffer=*/false);
                }
            }
            if ((pfds[0].revents & POLLIN) == 0) {
                continue;
            }
            const ssize_t n = read(tun_fd, buf.data(), buf.size());
            if (n <= 0) {
                continue;
            }
            const auto under_way = sdf.packets().begin(PacketsUnderWay::Path::Downlink);
            measurements.n6_received(static_cast<std::size_t>(n)); // TS 28.552 5.4.2.1

            const std::span<const std::uint8_t> packet(buf.data(), static_cast<std::size_t>(n));
            const auto outcome = downlink_rules.route(packet, fwd);
            if (outcome != downlink::Outcome::Forwarded &&
                outcome != downlink::Outcome::Buffering) {
                spdlog::debug("upf-datapath: downlink packet of {} octets not forwarded ({})",
                              n,
                              static_cast<int>(outcome));
                continue;
            }
            send_downlink(*fwd, packet, outcome == downlink::Outcome::Buffering);
        }
    }

    // Sends one downlink packet to the gNB and counts it, or keeps it for later.
    void send_downlink(downlink::Forward& fwd, std::span<const std::uint8_t> packet, bool buffer) {
        // ADR-0745: a packet matching an SDF PDR is sent in that PDR's QoS flow (its QER's QFI
        // in the PDU Session Container) and counted against that PDR's URR.
        // ADR-0878: not for one from the anchor UPF: the rules here are for packets from N6.
        const auto sdf_match = fwd.from_anchor || fwd.from_smf
                                   ? std::nullopt
                                   : sdf.classify(fwd.session_teid, packet, /*uplink=*/false);
        if (sdf_match.has_value() && sdf_match->gate_closed) {
            return; // TS 29.244 8.2.7: the SDF QER's downlink gate is closed; not counted
        }
        if (!fwd.from_anchor && !fwd.from_smf && !sdf_match.has_value() &&
            n9_sessions.anchor(fwd.session_teid).has_value()) {
            return; // ADR-0878: from N6, but of no flow that leaves here: no PDR, and nobody's bill
        }
        if (buffer) { // ADR-0863
            const auto pdr =
                downlink_rules.buffer(fwd.session_teid,
                                      packet,
                                      now_ms(),
                                      fwd.from_anchor ? std::optional(fwd.qfi) : std::nullopt,
                                      fwd.from_smf);
            if (pdr.has_value() && on_downlink_data) {
                on_downlink_data(fwd.session_teid, *pdr);
            }
            return;
        }
        if (!fwd.from_smf &&
            over_bit_rate(
                fwd.session_teid, RateLimiter::Direction::Downlink, sdf_match, packet.size())) {
            return; // over the flow's MBR or the DL Session-AMBR; dropped, not counted
        }
        if (sdf_match.has_value() && sdf_match->qfi.has_value() && *sdf_match->qfi != fwd.qfi) {
            fwd.gtpu = downlink::encapsulate(fwd.gnb_teid, *sdf_match->qfi, packet);
        }
        if (!send_gtpu(fwd.gnb_ipv4, fwd.gtpu)) {
            spdlog::warn("upf-datapath: downlink sendto failed: {}", std::strerror(errno));
            return;
        }
        measurements.n3_sent(fwd.gtpu.size()); // TS 28.552 5.4.1.2/5.4.1.4
        if (fwd.from_smf) {
            return;
        }
        // ADR-0646: the forwarded T-PDU counts toward the session's URR, as the XDP program
        // counts an uplink T-PDU (the IP packet, without the GTP-U encapsulation).
        if (sdf_match.has_value() && sdf_match->urr_id.has_value()) {
            report_sdf(fwd.session_teid,
                       sdf.count(fwd.session_teid,
                                 *sdf_match->urr_id,
                                 /*uplink=*/false,
                                 packet.size(),
                                 /*kernel=*/false));
        } else if (usage_meter.add_downlink(fwd.session_teid, packet.size())) {
            report_if_crossed(fwd.session_teid);
        }
    }

    // ADR-0646: reads the session's uplink count from urr_map and reports a threshold or quota
    // crossing of uplink + downlink, once (the meter latches it).
    void report_if_crossed(std::uint32_t teid) {
        UrrState state{};
        if (bpf_map_lookup_elem(urr_map_fd, &teid, &state) != 0) {
            return; // no URR: not measured
        }
        report(teid, usage_meter.check(teid, session_kernel_uplink(teid, state.total_octets)));
    }

    // ADR-0745: the XDP program counts every uplink T-PDU of the TEID; the octets an SDF PDR's
    // URR took are not the session URR's.
    std::uint64_t session_kernel_uplink(std::uint32_t teid, std::uint64_t kernel_total) const {
        const auto sdf_octets = sdf.kernel_uplink_octets(teid);
        return kernel_total > sdf_octets ? kernel_total - sdf_octets : 0;
    }

    void report(std::uint32_t teid, const std::optional<usage::Crossing>& crossing) {
        if (crossing.has_value() && on_usage_report) {
            on_usage_report(teid, *crossing);
        }
    }

    // ADR-0806: a URR measuring duration reaches its Time Threshold or Time Quota with no packet
    // (the Inactivity Detection Time after the last one, or continuously without one). At most
    // once a second, on the ring-buffer thread after each poll (which returns within 1 s), every
    // such URR is checked. A time crossing is therefore reported up to about a second late.
    std::uint64_t last_time_tick_ms = 0;
    void tick_time_measurement() {
        const std::uint64_t now = usage::now_ms();
        if (now < last_time_tick_ms + 1000) {
            return;
        }
        last_time_tick_ms = now;
        for (const auto teid : usage_meter.duration_teids()) {
            report_if_crossed(teid);
        }
        for (const auto& [teid, crossing] : sdf.check_time()) {
            report_sdf(teid, crossing);
        }
    }

    void report_sdf(std::uint32_t teid, const std::optional<sdf::Crossing>& crossing) {
        if (crossing.has_value() && on_sdf_usage_report) {
            on_sdf_usage_report(teid, *crossing);
        }
    }

    // Trampoline for ring_buffer__new's C callback signature -- unpacks ctx (an Impl*) and
    // forwards to process_tpdu_record, the directly unit-tested logic above.
    static int handle_tpdu_sample(void* ctx, void* data, std::size_t data_sz) {
        auto* impl = static_cast<Impl*>(ctx);
        if (data_sz < sizeof(TpduRecord)) {
            spdlog::warn("upf-datapath: ring buffer sample too small ({} bytes), ignoring",
                         data_sz);
            return 0;
        }
        const auto& rec = *static_cast<const TpduRecord*>(data);
        const auto under_way = impl->sdf.packets().begin(PacketsUnderWay::Path::Kernel);
        // ADR-0654: the XDP program accepted this G-PDU (only E/S/PN=0 G-PDUs reach the ring
        // buffer), so it is an incoming N3 data PDU of 8 header octets plus the T-PDU.
        if (rec.length <= sizeof(rec.data)) {
            impl->measurements.n3_received(8U + rec.length);
        }
        // ADR-0745: classified before it is forwarded -- a closed SDF QER uplink gate (TS 29.244
        // 8.2.7) drops the T-PDU uncounted; the kernel's per-TEID count of it is given back to the
        // session URR as well (session_kernel_uplink()).
        std::optional<sdf::Match> sdf_match;
        if (rec.length <= sizeof(rec.data)) {
            sdf_match = impl->sdf.classify(
                rec.teid, std::span<const std::uint8_t>(rec.data, rec.length), /*uplink=*/true);
        }
        // ADR-0879: the kernel checked the session's bit rate, the flow's is checked here.
        if ((sdf_match.has_value() && sdf_match->gate_closed) ||
            impl->over_flow_mbr(rec.teid, RateLimiter::Direction::Uplink, sdf_match, rec.length)) {
            impl->sdf.kernel_uplink_dropped(rec.teid, rec.length);
            return 0;
        }
        if (rec.length <= sizeof(rec.data)) { // ADR-0881, as in run_uplink
            const std::span<const std::uint8_t> tpdu(rec.data, rec.length);
            const auto smf = impl->smf_for(rec.teid, sdf_match);
            if (smf.has_value()) {
                static_cast<void>(impl->send_to_anchor(*smf, /*qfi=*/0, tpdu));
            }
            if (smf.has_value() || !impl->sdf.from_ue(rec.teid, tpdu)) {
                impl->sdf.kernel_uplink_dropped(rec.teid, rec.length);
                return 0;
            }
        }
        if (const auto anchor = impl->anchor_for(rec.teid, sdf_match);
            anchor.has_value() && rec.length <= sizeof(rec.data)) { // ADR-0878
            const std::span<const std::uint8_t> tpdu(rec.data, rec.length);
            static_cast<void>(impl->send_to_anchor(*anchor, /*qfi=*/0, tpdu));
            if (impl->on_packet) {
                impl->on_packet(rec.teid, downlink::encapsulate(rec.teid, 0, tpdu, true));
            }
        } else if (detail::process_tpdu_record(rec, data_sz, impl->tun_fd, impl->on_packet)) {
            impl->measurements.n6_sent(rec.length);
        }
        // ADR-0745: the kernel counted these octets for the TEID; when an SDF PDR's URR takes
        // them, session_kernel_uplink() gives them back to the session URR.
        if (sdf_match.has_value() && sdf_match->urr_id.has_value()) {
            impl->report_sdf(
                rec.teid,
                impl->sdf.count(rec.teid, *sdf_match->urr_id, true, rec.length, /*kernel=*/true));
        }
        // ADR-0646: the kernel only sees the uplink, so once the session has downlink octets an
        // uplink packet can make uplink + downlink cross a threshold the uplink alone has not.
        // ADR-0803: since-last-report re-applies the threshold after each report, while the
        // kernel's latch fires once until the CP re-arms it, so every uplink T-PDU is checked.
        // ADR-0806: an uplink T-PDU of the session URR keeps its duration measurement running
        // (the kernel counted its octets, so the meter sees only its time); a URR that measures
        // duration is checked on every one.
        const bool measures_time = !(sdf_match.has_value() && sdf_match->urr_id.has_value()) &&
                                   impl->usage_meter.touch(rec.teid);
        const auto counted = impl->usage_meter.counts(rec.teid);
        if (counted.has_value() &&
            (counted->downlink > 0 || counted->uplink > 0 || measures_time ||
             impl->usage_meter.mode() == usage::ReportingMode::SinceLastReport)) {
            impl->report_if_crossed(rec.teid);
        }
        return 0;
    }

    // A static member function (not a free function like handle_tpdu_sample above) specifically
    // because it needs to name the complete Impl type to reach on_usage_report -- Impl is a
    // private nested type of Datapath, so only Datapath's own members (this one included) can
    // refer to it by name at all.
    static int handle_usage_report_sample(void* ctx, void* data, std::size_t data_sz) {
        auto* impl = static_cast<Impl*>(ctx);
        if (data_sz < sizeof(UsageReportEventRecord)) {
            spdlog::warn("upf-datapath: usage report ring buffer sample too small ({} bytes), "
                         "ignoring",
                         data_sz);
            return 0;
        }
        // ADR-0646: the kernel's event is for the uplink alone crossing; the meter adds the
        // downlink and drops the event when a userspace check already reported the crossing.
        const auto* rec = static_cast<const UsageReportEventRecord*>(data);
        impl->report(rec->teid,
                     impl->usage_meter.check(
                         rec->teid, impl->session_kernel_uplink(rec->teid, rec->total_octets)));
        return 0;
    }

    ~Impl() {
        stop_uplink.store(true);
        if (uplink_thread.joinable()) {
            uplink_thread.join(); // before tun_fd is closed below
        }
        if (n3_rx_fd >= 0) {
            close(n3_rx_fd);
        }
        stop_downlink.store(true);
        if (downlink_thread.joinable()) {
            downlink_thread.join(); // before tun_fd is closed below
        }
        if (wake_fd >= 0) {
            close(wake_fd);
        }
        if (n3_udp_fd >= 0) {
            close(n3_udp_fd);
        }
        stop_polling = true;
        if (poll_thread.joinable()) {
            // ring_buffer__poll below runs with a bounded timeout specifically so this join
            // doesn't block indefinitely on shutdown -- moot today (UPF never terminates, see
            // main.cpp's own disclosed simplification) but correct regardless.
            poll_thread.join();
        }
        if (rb != nullptr) {
            ring_buffer__free(rb);
        }
        if (n3_ifindex != 0) {
            bpf_xdp_attach(n3_ifindex, -1, XDP_FLAGS_SKB_MODE, nullptr); // detach
        }
        if (obj != nullptr) {
            bpf_object__close(obj);
        }
        if (tun_fd >= 0) {
            close(tun_fd);
        }
        run_ip_command(std::string("link del ") + kN3Iface); // removes both veth peers at once
        if (n3_peer_netns_fd >= 0) {
            close(n3_peer_netns_fd);
        }
    }
};

Datapath::Datapath() : impl_(std::make_unique<Impl>()) {}
Datapath::Datapath(Datapath&&) noexcept = default;
Datapath& Datapath::operator=(Datapath&&) noexcept = default;
Datapath::~Datapath() = default;

meas::Snapshot Datapath::measurements() const {
    if (!impl_) {
        return {};
    }
    auto snapshot = impl_->measurements.snapshot();
    const auto buffer = impl_->downlink_rules.buffer_stats();
    snapshot.dl_buffered_pkts = buffer.buffered;
    snapshot.dl_buffer_discarded_pkts = buffer.discarded;
    if (impl_->n3_rx_fd >= 0) {
        std::array<std::uint32_t, SK_MEMINFO_VARS> info{};
        socklen_t len = sizeof(info);
        if (getsockopt(impl_->n3_rx_fd, SOL_SOCKET, SO_MEMINFO, info.data(), &len) == 0) {
            snapshot.n3_rx_dropped_pkts = info[SK_MEMINFO_DROPS];
        }
    }
    return snapshot;
}

std::optional<Datapath> Datapath::create(UsageReportHandler on_usage_report,
                                         PacketHandler on_packet) {
    Datapath dp;
    dp.impl_->on_usage_report = std::move(on_usage_report);
    dp.impl_->on_packet = std::move(on_packet);

    // ADR-0872: a UPF that was killed leaves its veth pair, but not its TUN device, which exists
    // only while a process has it open.
    if (if_nametoindex(kN3Iface) != 0) {
        if (if_nametoindex(kTunIface) != 0) {
            spdlog::error("upf-datapath: {} is in use, another UPF runs on this host", kTunIface);
            return std::nullopt;
        }
        spdlog::warn("upf-datapath: removing {}, left over from a UPF that was killed", kN3Iface);
        run_ip_command(std::string("link del ") + kN3Iface);
    }
    if (!run_ip_command(std::string("link add ") + kN3Iface + " type veth peer name " +
                        kN3PeerIface)) {
        return std::nullopt;
    }
    // kN3PeerIface moves into its own namespace before anything else touches it -- see
    // kN3PeerIface's comment for why (avoids two same-namespace /30 routes breaking ARP).
    dp.impl_->n3_peer_netns_fd = create_network_namespace();
    if (dp.impl_->n3_peer_netns_fd < 0) {
        return std::nullopt;
    }
    if (!run_ip_command(std::string("link set ") + kN3PeerIface + " netns /proc/self/fd/" +
                        std::to_string(dp.impl_->n3_peer_netns_fd))) {
        return std::nullopt;
    }
    if (!run_ip_command(std::string("link set ") + kN3Iface + " up") ||
        !run_ip_command_in(dp.impl_->n3_peer_netns_fd,
                           std::string("link set ") + kN3PeerIface + " up")) {
        return std::nullopt;
    }
    // Addresses only matter for a human/tcpdump inspecting the veth pair directly -- the XDP
    // program itself matches on GTP-U/TEID content, not on these addresses.
    run_ip_command(std::string("addr add 10.99.0.1/30 dev ") + kN3Iface);
    run_ip_command_in(dp.impl_->n3_peer_netns_fd,
                      std::string("addr add 10.99.0.2/30 dev ") + kN3PeerIface);

    dp.impl_->tun_fd = create_tun_device(kTunIface);
    if (dp.impl_->tun_fd < 0) {
        return std::nullopt;
    }
    if (!run_ip_command(std::string("link set ") + kTunIface + " up")) {
        return std::nullopt;
    }

    dp.impl_->obj = bpf_object__open_file(GTPU_BPF_OBJ_PATH, nullptr);
    if (dp.impl_->obj == nullptr) {
        spdlog::error("upf-datapath: bpf_object__open_file({}) failed", GTPU_BPF_OBJ_PATH);
        return std::nullopt;
    }
    if (bpf_object__load(dp.impl_->obj) != 0) {
        spdlog::error("upf-datapath: bpf_object__load failed -- likely missing CAP_BPF, see "
                      "nfs/upf/src/datapath.hpp's own comment");
        return std::nullopt;
    }

    bpf_program* prog = bpf_object__find_program_by_name(dp.impl_->obj, "gtpu_decap_prog");
    if (prog == nullptr) {
        spdlog::error("upf-datapath: gtpu_decap_prog not found in {}", GTPU_BPF_OBJ_PATH);
        return std::nullopt;
    }
    dp.impl_->n3_ifindex = static_cast<int>(if_nametoindex(kN3Iface));
    if (dp.impl_->n3_ifindex == 0) {
        spdlog::error("upf-datapath: if_nametoindex({}) failed", kN3Iface);
        return std::nullopt;
    }
    if (bpf_xdp_attach(dp.impl_->n3_ifindex, bpf_program__fd(prog), XDP_FLAGS_SKB_MODE, nullptr) !=
        0) {
        spdlog::error("upf-datapath: bpf_xdp_attach to {} failed -- likely missing CAP_NET_ADMIN",
                      kN3Iface);
        dp.impl_->n3_ifindex = 0; // nothing to detach in the destructor
        return std::nullopt;
    }

    bpf_map* teid_map = bpf_object__find_map_by_name(dp.impl_->obj, "teid_map");
    bpf_map* ringbuf_map = bpf_object__find_map_by_name(dp.impl_->obj, "tpdu_ringbuf");
    bpf_map* urr_map = bpf_object__find_map_by_name(dp.impl_->obj, "urr_map");
    bpf_map* qer_map = bpf_object__find_map_by_name(dp.impl_->obj, "qer_map"); // ADR-0071
    bpf_map* usage_ringbuf_map =
        bpf_object__find_map_by_name(dp.impl_->obj, "usage_report_ringbuf");
    if (teid_map == nullptr || ringbuf_map == nullptr || urr_map == nullptr || qer_map == nullptr ||
        usage_ringbuf_map == nullptr) {
        spdlog::error("upf-datapath: expected BPF maps not found in {}", GTPU_BPF_OBJ_PATH);
        return std::nullopt;
    }
    dp.impl_->teid_map_fd = bpf_map__fd(teid_map);
    dp.impl_->urr_map_fd = bpf_map__fd(urr_map);
    dp.impl_->qer_map_fd = bpf_map__fd(qer_map);

    dp.impl_->rb = ring_buffer__new(
        bpf_map__fd(ringbuf_map), Impl::handle_tpdu_sample, dp.impl_.get(), nullptr);
    if (dp.impl_->rb == nullptr) {
        spdlog::error("upf-datapath: ring_buffer__new failed");
        return std::nullopt;
    }
    // Second BPF map added to the *same* ring_buffer manager/poll loop (not a second thread) --
    // libbpf's ring_buffer__poll() services every map added via ring_buffer__add() together.
    if (ring_buffer__add(dp.impl_->rb,
                         bpf_map__fd(usage_ringbuf_map),
                         Impl::handle_usage_report_sample,
                         dp.impl_.get()) != 0) {
        spdlog::error("upf-datapath: ring_buffer__add(usage_report_ringbuf) failed");
        return std::nullopt;
    }

    Impl* impl_ptr = dp.impl_.get();
    dp.impl_->poll_thread = std::thread([impl_ptr]() {
        while (!impl_ptr->stop_polling) {
            // 1s timeout: bounds how long a future shutdown would need to wait for this thread
            // to notice stop_polling -- moot today (UPF never terminates) but a correct choice
            // regardless of that.
            const int n = ring_buffer__poll(impl_ptr->rb, 1000);
            if (n < 0) {
                spdlog::warn("upf-datapath: ring_buffer__poll error {}", n);
            }
            impl_ptr->tick_time_measurement();
        }
    });

    spdlog::info("upf-datapath: real eBPF/XDP GTP-U decapsulation active on {} (generic/SKB "
                 "mode), delivering decapsulated T-PDUs to {}",
                 kN3Iface,
                 kTunIface);
    return dp;
}

bool Datapath::configure_n6(const N6Config& n6) {
    bool ok =
        run_ip_command(std::string("link set ") + kTunIface + " mtu " + std::to_string(n6.mtu));
    for (const auto& pool : n6.ue_pools) {
        const std::string family = pool.find(':') == std::string::npos ? "" : "-6 ";
        ok = run_ip_command(family + "route replace " + pool + " dev " + kTunIface) && ok;
    }
    spdlog::info("upf-datapath: N6 on {}: MTU {}, {} UE address pool(s) routed{}",
                 kTunIface,
                 n6.mtu,
                 n6.ue_pools.size(),
                 ok ? "" : " -- with errors");
    return ok;
}

bool Datapath::register_teid(std::uint32_t teid) {
    impl_->uplink_sessions.add(teid); // ADR-0647: the userspace N3 path needs no BPF map
    constexpr std::uint32_t kDummyValue = 1;
    if (bpf_map_update_elem(impl_->teid_map_fd, &teid, &kDummyValue, BPF_ANY) != 0) {
        spdlog::warn("upf-datapath: failed to register TEID {:#x} with the XDP program", teid);
        return false;
    }
    return true;
}

bool Datapath::register_urr(std::uint32_t teid,
                            std::uint64_t volume_threshold_octets,
                            std::uint64_t volume_quota_octets) {
    UrrState state{};
    state.volume_threshold = volume_threshold_octets;
    state.volume_quota = volume_quota_octets;
    state.total_octets = 0;
    state.threshold_reported = 0;
    state.quota_reported = 0;
    if (bpf_map_update_elem(impl_->urr_map_fd, &teid, &state, BPF_ANY) != 0) {
        spdlog::warn("upf-datapath: failed to register URR for TEID {:#x} with the XDP program",
                     teid);
        return false;
    }
    impl_->usage_meter.provision(teid, volume_threshold_octets, volume_quota_octets); // ADR-0646
    return true;
}

bool Datapath::update_urr_thresholds(std::uint32_t teid,
                                     std::uint64_t new_volume_threshold_octets,
                                     std::uint64_t new_volume_quota_octets) {
    UrrState state{};
    if (bpf_map_lookup_elem(impl_->urr_map_fd, &teid, &state) != 0) {
        spdlog::warn("upf-datapath: no URR registered for TEID {:#x}, cannot update thresholds",
                     teid);
        return false;
    }
    state.volume_threshold = new_volume_threshold_octets;
    state.volume_quota = new_volume_quota_octets;
    // total_octets deliberately left as read -- see this method's own header comment. Both latches
    // reset so the newly-provisioned (necessarily higher) values can be crossed and reported again.
    state.threshold_reported = 0;
    state.quota_reported = 0;
    if (bpf_map_update_elem(impl_->urr_map_fd, &teid, &state, BPF_EXIST) != 0) {
        spdlog::warn("upf-datapath: failed to update URR thresholds for TEID {:#x}", teid);
        return false;
    }
    impl_->usage_meter.update(teid, new_volume_threshold_octets, new_volume_quota_octets);
    return true;
}

bool Datapath::register_qer(std::uint32_t teid,
                            bool ul_gate_closed,
                            bool dl_gate_closed,
                            std::uint32_t mbr_ul_kbps,
                            std::uint64_t mbr_dl_kbps) {
    QerState state{};
    state.ul_gate_closed = ul_gate_closed ? 1 : 0;
    state.dl_gate_closed = dl_gate_closed ? 1 : 0;
    state.mbr_ul_kbps = mbr_ul_kbps;
    state.bucket_bytes = 0;
    state.last_refill_ns = 0;
    impl_->downlink_rules.set_gate_closed(teid, dl_gate_closed);  // ADR-0645
    impl_->uplink_sessions.set_gate_closed(teid, ul_gate_closed); // ADR-0647
    impl_->session_ambr.set(teid, mbr_ul_kbps, mbr_dl_kbps);      // ADR-0846
    if (bpf_map_update_elem(impl_->qer_map_fd, &teid, &state, BPF_ANY) != 0) {
        spdlog::warn("upf-datapath: failed to register QER for TEID {:#x} with the XDP program",
                     teid);
        return false;
    }
    return true;
}

bool Datapath::update_qer(std::uint32_t teid,
                          std::optional<bool> ul_gate_closed,
                          std::optional<bool> dl_gate_closed,
                          std::optional<std::uint32_t> mbr_ul_kbps,
                          std::optional<std::uint64_t> mbr_dl_kbps) {
    QerState state{};
    if (bpf_map_lookup_elem(impl_->qer_map_fd, &teid, &state) != 0) {
        spdlog::warn("upf-datapath: no QER registered for TEID {:#x}, cannot update", teid);
        return false;
    }
    if (ul_gate_closed.has_value()) {
        state.ul_gate_closed = *ul_gate_closed ? 1 : 0;
        impl_->uplink_sessions.set_gate_closed(teid, *ul_gate_closed); // ADR-0647
    }
    if (dl_gate_closed.has_value()) {
        state.dl_gate_closed = *dl_gate_closed ? 1 : 0;
        impl_->downlink_rules.set_gate_closed(teid, *dl_gate_closed); // ADR-0645
    }
    if (mbr_ul_kbps.has_value()) {
        state.mbr_ul_kbps = *mbr_ul_kbps;
        // ADR-0846: one Maximum Bitrate IE carries both directions (TS 29.244 8.2.8).
        impl_->session_ambr.update(teid, *mbr_ul_kbps, mbr_dl_kbps.value_or(0));
    }
    // bucket_bytes/last_refill_ns deliberately left as read -- see this method's own header
    // comment on why an Update preserves the running token bucket rather than resetting it.
    if (bpf_map_update_elem(impl_->qer_map_fd, &teid, &state, BPF_EXIST) != 0) {
        spdlog::warn("upf-datapath: failed to update QER for TEID {:#x}", teid);
        return false;
    }
    return true;
}

bool Datapath::remove_qer(std::uint32_t teid) {
    impl_->downlink_rules.set_gate_closed(teid, false);  // ADR-0645: no QER, no gate
    impl_->uplink_sessions.set_gate_closed(teid, false); // ADR-0647
    impl_->session_ambr.remove(teid);                    // ADR-0846
    if (bpf_map_delete_elem(impl_->qer_map_fd, &teid) != 0) {
        spdlog::warn("upf-datapath: no QER registered for TEID {:#x}, cannot remove", teid);
        return false;
    }
    return true;
}

std::optional<usage::Volumes> Datapath::remove_teid(std::uint32_t teid) {
    std::optional<usage::Volumes> volumes;
    UrrState urr_state{};
    // ADR-0646: the uplink from the kernel, the downlink from the meter. The downlink entry goes
    // first, so a T-PDU the downlink thread forwards after this point is not counted.
    impl_->downlink_rules.remove(teid);
    impl_->uplink_sessions.remove(teid);            // ADR-0647
    impl_->n9_sessions.remove(teid);                // ADR-0878
    impl_->n4u_sessions.remove(teid);               // ADR-0881
    impl_->forwarding.remove(teid);                 // ADR-0882
    impl_->session_ambr.remove(teid);               // ADR-0846
    static_cast<void>(impl_->sdf.packets().wait()); // ADR-0883
    // ADR-0803: the meter reports the session URR's final usage in the configured mode -- the
    // whole session's usage, or the usage since the last Usage Report (TS 29.244 5.2.2.3.1).
    if (bpf_map_lookup_elem(impl_->urr_map_fd, &teid, &urr_state) == 0) {
        volumes = impl_->usage_meter.remove_final(
            teid, impl_->session_kernel_uplink(teid, urr_state.total_octets));
    } else {
        impl_->usage_meter.remove(teid);
    }
    bpf_map_delete_elem(impl_->urr_map_fd, &teid);
    bpf_map_delete_elem(impl_->qer_map_fd, &teid);
    bpf_map_delete_elem(impl_->teid_map_fd, &teid);
    return volumes;
}

std::optional<usage::Volumes> Datapath::session_volumes(std::uint32_t teid) const {
    // ADR-0661: the same sum remove_teid reports, read without removing anything.
    const auto counted = impl_->usage_meter.counts(teid);
    UrrState urr_state{};
    if (!counted.has_value() || bpf_map_lookup_elem(impl_->urr_map_fd, &teid, &urr_state) != 0) {
        return std::nullopt;
    }
    const std::uint64_t uplink =
        impl_->session_kernel_uplink(teid, urr_state.total_octets) + counted->uplink;
    return usage::Volumes{uplink + counted->downlink, uplink, counted->downlink};
}

void Datapath::set_reporting_mode(usage::ReportingMode mode) {
    impl_->usage_meter.set_mode(mode);
    impl_->sdf.set_reporting_mode(mode);
}

void Datapath::set_sdf_usage_report_handler(SdfUsageReportHandler handler) {
    impl_->on_sdf_usage_report = std::move(handler);
}

void Datapath::set_anchor(std::uint32_t teid, const n9::Anchor& anchor, std::uint32_t n9_teid) {
    impl_->n9_sessions.set_anchor(teid, anchor);
    impl_->n9_sessions.add_tunnel(n9_teid, teid);
}

void Datapath::set_smf_tunnel(std::uint32_t teid, const n9::Anchor& smf) {
    impl_->n4u_sessions.set_anchor(teid, smf);
}

void Datapath::add_n4u_tunnel(std::uint32_t teid, std::uint32_t n4u_teid) {
    impl_->n4u_sessions.add_tunnel(n4u_teid, teid);
}

sdf::Classifier& Datapath::sdf_classifier() {
    return impl_->sdf;
}

std::vector<std::pair<std::uint32_t, usage::Volumes>> Datapath::remove_sdf(std::uint32_t teid) {
    return impl_->sdf.remove(teid);
}

bool Datapath::set_urr_time(std::uint32_t teid, const usage::TimeLimits& limits) {
    return impl_->usage_meter.set_time(teid, limits);
}

bool Datapath::update_urr_time(std::uint32_t teid,
                               std::optional<std::uint32_t> threshold_s,
                               std::optional<std::uint32_t> quota_s,
                               std::optional<std::uint32_t> inactivity_detection_s) {
    return impl_->usage_meter.update_time(teid, threshold_s, quota_s, inactivity_detection_s);
}

std::optional<std::uint32_t> Datapath::final_duration_s(std::uint32_t teid) const {
    return impl_->usage_meter.final_duration_s(teid);
}

std::vector<std::pair<std::uint32_t, std::uint32_t>>
Datapath::final_sdf_durations(std::uint32_t teid) const {
    return impl_->sdf.final_durations(teid);
}

bool Datapath::enable_downlink(std::array<std::uint8_t, 4> n3_ipv4) {
    if (impl_->n3_udp_fd >= 0) {
        return true;
    }
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        spdlog::error("upf-datapath: downlink socket() failed: {}", std::strerror(errno));
        return false;
    }
    // Source port left to the kernel: TS 29.281 4.4.2.3 fixes only the destination port, and
    // binding 2152 here would take the port without reading uplink G-PDUs from it (ADR-0645).
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = 0;
    std::memcpy(&local.sin_addr.s_addr, n3_ipv4.data(), 4);
    if (bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
        spdlog::error("upf-datapath: downlink bind to {}.{}.{}.{} failed: {}",
                      n3_ipv4[0],
                      n3_ipv4[1],
                      n3_ipv4[2],
                      n3_ipv4[3],
                      std::strerror(errno));
        close(fd);
        return false;
    }
    impl_->n3_udp_fd = fd;
    impl_->downlink_thread = std::thread([impl = impl_.get()] { impl->run_downlink(); });
    spdlog::info("upf-datapath: userspace downlink active, {} to GTP-U from {}.{}.{}.{}",
                 kTunIface,
                 n3_ipv4[0],
                 n3_ipv4[1],
                 n3_ipv4[2],
                 n3_ipv4[3]);
    return true;
}

bool Datapath::enable_uplink(std::array<std::uint8_t, 4> n3_ipv4, int receive_buffer_kilobytes) {
    if (impl_->n3_rx_fd >= 0) {
        return true;
    }
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        spdlog::error("upf-datapath: N3 uplink socket() failed: {}", std::strerror(errno));
        return false;
    }
    // ADR-0866. SO_RCVBUFFORCE (CAP_NET_ADMIN, which the TUN device needs too) is not limited by
    // net.core.rmem_max; SO_RCVBUF is, silently. socket(7): the kernel doubles the value, and
    // reads back the doubled one.
    const int wanted = receive_buffer_kilobytes * 1024 / 2;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &wanted, sizeof(wanted)) != 0) {
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &wanted, sizeof(wanted));
    }
    int granted = 0;
    socklen_t granted_len = sizeof(granted);
    getsockopt(fd, SOL_SOCKET, SO_RCVBUF, &granted, &granted_len);
    if (granted / 1024 < receive_buffer_kilobytes) {
        spdlog::warn("upf-datapath: N3 receive buffer is {} KB, not the {} KB asked for: raise "
                     "net.core.rmem_max or give CAP_NET_ADMIN",
                     granted / 1024,
                     receive_buffer_kilobytes);
    }
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_port = htons(downlink::kGtpuPort);
    std::memcpy(&local.sin_addr.s_addr, n3_ipv4.data(), 4);
    if (bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
        spdlog::error("upf-datapath: N3 uplink bind to {}.{}.{}.{}:{} failed: {}",
                      n3_ipv4[0],
                      n3_ipv4[1],
                      n3_ipv4[2],
                      n3_ipv4[3],
                      downlink::kGtpuPort,
                      std::strerror(errno));
        close(fd);
        return false;
    }
    impl_->n3_rx_fd = fd;
    impl_->uplink_thread = std::thread([impl = impl_.get()] { impl->run_uplink(); });
    spdlog::info("upf-datapath: userspace N3 uplink active, GTP-U on {}.{}.{}.{}:{} to {}",
                 n3_ipv4[0],
                 n3_ipv4[1],
                 n3_ipv4[2],
                 n3_ipv4[3],
                 downlink::kGtpuPort,
                 kTunIface);
    return true;
}

void Datapath::set_downlink_target(std::uint32_t teid,
                                   const pfcp_core::UeAddresses& ue,
                                   std::uint32_t gnb_teid,
                                   std::array<std::uint8_t, 4> gnb_ipv4,
                                   std::uint16_t pdr_id,
                                   std::uint32_t far_id) {
    impl_->downlink_rules.set_target(teid, ue, gnb_teid, gnb_ipv4);
    impl_->downlink_rules.set_rule_ids(teid, pdr_id, far_id);
    impl_->wake_downlink();
}

bool Datapath::set_downlink_action(std::uint32_t teid,
                                   std::uint32_t far_id,
                                   downlink::Action action,
                                   bool notify) {
    const bool known = impl_->downlink_rules.set_action(teid, far_id, action, notify);
    impl_->wake_downlink();
    return known;
}

bool Datapath::retarget_downlink(std::uint32_t teid,
                                 std::uint32_t far_id,
                                 std::uint32_t gnb_teid,
                                 std::array<std::uint8_t, 4> gnb_ipv4,
                                 bool end_marker) {
    const bool known = impl_->downlink_rules.retarget(teid, far_id, gnb_teid, gnb_ipv4, end_marker);
    impl_->wake_downlink();
    return known;
}

n9::ForwardingTable& Datapath::forwarding() {
    return impl_->forwarding;
}

void Datapath::set_downlink_buffering(const downlink::BufferLimits& limits,
                                      DownlinkDataHandler handler) {
    impl_->downlink_rules.set_buffer_limits(limits);
    impl_->on_downlink_data = std::move(handler);
}

void Datapath::set_downlink_qfi(std::uint32_t teid, std::uint8_t qfi) {
    impl_->downlink_rules.set_qfi(teid, qfi);
}

} // namespace upf
