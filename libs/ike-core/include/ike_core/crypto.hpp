#pragma once

#include <functional>
#include <memory>
#include <string>

#include "ike_core/message.hpp"

// Algorithms and keys of IKEv2 and ESP: TS 33.210 V19.3.0 5.3 and 5.4.2, RFC 7296 2.13 to 2.17,
// RFC 5282 (AES-GCM in IKE), RFC 7427 (signatures). Failures of OpenSSL itself throw.
namespace ike {

// Transform IDs of the IANA IKEv2 registry, those that this library can do.
enum EncrId : std::uint16_t { kEncrAesCbc = 12, kEncrNull = 11, kEncrAesGcm16 = 20 };
enum IntegId : std::uint16_t {
    kIntegNone = 0,
    kIntegSha1_96 = 2,
    kIntegSha256_128 = 12,
    kIntegSha384_192 = 13
};
enum PrfId : std::uint16_t { kPrfSha1 = 2, kPrfSha256 = 5, kPrfSha384 = 6 };
enum DhId : std::uint16_t { kModp2048 = 14, kEcp256 = 19, kEcp384 = 20, kX25519 = 31 };

struct Cipher { // of an IKE SA or of an ESP SA
    std::uint16_t encr = kEncrAesGcm16;
    std::uint16_t key_bits = 128; // 0 for NULL
    std::uint16_t integ = kIntegNone;
    bool aead() const { return encr == kEncrAesGcm16; }
    std::size_t encr_key_size() const; // with the salt of AES-GCM
    std::size_t integ_key_size() const;
    std::size_t icv_size() const;
    bool operator==(const Cipher&) const = default;
};
std::string describe(const Cipher& cipher);

// What the operator allows, in the order of preference. Names: "aes128-gcm", "aes256-gcm",
// "aes128-cbc", "aes256-cbc", "null"; "sha256", "sha384", "sha1"; "ecp256", "ecp384", "x25519",
// "modp2048". An unknown name is refused with std::invalid_argument.
struct Policy {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> encryption; // transform ID, key bits
    std::vector<std::uint16_t> integrity, prf, groups;
};
Policy policy(const std::vector<std::string>& encryption,
              const std::vector<std::string>& integrity,
              const std::vector<std::string>& prf,
              const std::vector<std::string>& groups);

struct IkeChoice {
    Cipher cipher;
    std::uint16_t prf = kPrfSha256, group = kEcp256;
    Proposal answer;
};
// The first proposal of the peer that has something allowed of each kind.
std::optional<IkeChoice> choose_ike(const std::vector<Proposal>& offered, const Policy& allowed);
struct ChildChoice {
    Cipher cipher;
    std::uint32_t peer_spi = 0;
    Proposal answer; // without our SPI
};
std::optional<ChildChoice> choose_child(const std::vector<Proposal>& offered,
                                        const Policy& allowed);
// What we offer for a child SA; each cipher is a proposal of its own.
std::vector<Proposal> child_offer(const Policy& allowed, std::uint32_t spi);

void random(std::span<std::uint8_t> out);
Bytes random(std::size_t size);
bool equal(View a, View b); // in constant time

// Keys that are overwritten when they go.
class Secret {
public:
    Secret() = default;
    explicit Secret(Bytes value) : value_(std::move(value)) {}
    ~Secret() { wipe(); }
    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
    Secret(Secret&& other) noexcept : value_(std::move(other.value_)) { other.value_.clear(); }
    Secret& operator=(Secret&& other) noexcept {
        if (this != &other) {
            wipe();
            value_ = std::move(other.value_);
            other.value_.clear();
        }
        return *this;
    }
    // NOLINTNEXTLINE(google-explicit-constructor)
    operator View() const { return value_; }
    std::size_t size() const { return value_.size(); }

private:
    void wipe();
    Bytes value_;
};

// An ephemeral Diffie-Hellman key.
class KeyExchange {
public:
    explicit KeyExchange(std::uint16_t group);
    const Bytes& public_value() const { return public_; }
    // Nothing when the peer's value is not a valid one of this group.
    std::optional<Secret> shared(View peer) const;

private:
    std::uint16_t group_;
    std::shared_ptr<void> key_;
    Bytes public_;
};

Bytes prf(std::uint16_t id, View key, View data);
Bytes prf_plus(std::uint16_t id, View key, View seed, std::size_t size);

struct IkeKeys {
    Cipher cipher;
    std::uint16_t prf = 0;
    Secret d, ai, ar, ei, er, pi, pr;
};
IkeKeys derive_ike(const IkeChoice& choice,
                   View shared,
                   View nonce_i,
                   View nonce_r,
                   std::uint64_t spi_i,
                   std::uint64_t spi_r);

struct ChildKeys { // the initiator is the one of the exchange that makes the SA
    Secret encr_i, integ_i, encr_r, integ_r;
};
ChildKeys derive_child(const IkeKeys& ike, const Cipher& cipher, View nonce_i, View nonce_r);

// A whole message with everything in an Encrypted payload, and back. `from_initiator` is the side
// of the IKE SA that sends it.
Bytes seal(const IkeKeys& keys,
           Header header,
           const std::vector<Payload>& payloads,
           bool from_initiator);
std::optional<std::vector<Payload>>
open(const IkeKeys& keys, View datagram, const Message& message, bool from_initiator);

// RFC 7296 2.15: what a side signs: its first message, the other side's nonce, and
// prf(SK_p, its ID payload).
Bytes signed_octets(std::uint16_t prf_id, View first_message, View nonce, View sk_p, View id);
Bytes shared_key_mic(std::uint16_t prf_id, View secret, View octets); // method 2

inline constexpr std::uint8_t kAuthRsa = 1, kAuthSharedKey = 2, kAuthEcdsa256 = 9,
                              kAuthDigital = 14;
// The gateway's certificate and its key.
class Identity {
public:
    Identity(const std::string& certificate_path, const std::string& key_path);
    const Bytes& certificate() const { return der_; } // X.509, RFC 7296 encoding 4
    // `sha2`: the peer said that it can do RFC 7427 with SHA-256. Without it RFC 7296 leaves
    // SHA-1 for an RSA key.
    std::pair<std::uint8_t, Bytes> sign(View octets, bool sha2) const;

private:
    std::shared_ptr<void> key_;
    Bytes der_;
    bool rsa_ = false;
};
// For the phone's side in tests.
bool verify(View certificate, std::uint8_t method, View signature, View octets);

Bytes sha1(std::initializer_list<View> parts); // NAT detection, RFC 7296 2.23

} // namespace ike
