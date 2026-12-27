#pragma once

// MMS protocol data units, OMA-TS-MMS_ENC-V1_3-20110913-A chapters 6 and 7: header fields, each a
// one-octet name and a value encoded as in WSP, then the content.
//
// Only the message type decides what is in a PDU, so this is one container for all of them: known
// fields have readers and writers here, others are kept as they came.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace mmsc {

using Bytes = std::vector<std::uint8_t>;

enum class MessageType : std::uint8_t { // 7.3.30
    kSendReq = 128,
    kSendConf = 129,
    kNotificationInd = 130,
    kNotifyRespInd = 131,
    kRetrieveConf = 132,
    kAcknowledgeInd = 133,
    kDeliveryInd = 134,
};

enum class FieldName : std::uint8_t { // table 25
    kBcc = 0x01,
    kCc = 0x02,
    kContentLocation = 0x03,
    kContentType = 0x04,
    kDate = 0x05,
    kDeliveryReport = 0x06,
    kDeliveryTime = 0x07,
    kExpiry = 0x08,
    kFrom = 0x09,
    kMessageClass = 0x0A,
    kMessageId = 0x0B,
    kMessageType = 0x0C,
    kMmsVersion = 0x0D,
    kMessageSize = 0x0E,
    kPriority = 0x0F,
    kReadReport = 0x10,
    kReportAllowed = 0x11,
    kResponseStatus = 0x12,
    kResponseText = 0x13,
    kSenderVisibility = 0x14,
    kStatus = 0x15,
    kSubject = 0x16,
    kTo = 0x17,
    kTransactionId = 0x18,
    kRetrieveStatus = 0x19,
    kRetrieveText = 0x1A,
    kReplyCharging = 0x1C,
    kApplicId = 0x37,
    kReplyApplicId = 0x38,
    kAuxApplicInfo = 0x39,
    kContentClass = 0x3A,
    kDrmContent = 0x3B,
    kAdaptationAllowed = 0x3C,
};

inline constexpr std::uint8_t kYes = 128; // of every Yes | No value
inline constexpr std::uint8_t kNo = 129;

struct ResponseStatus { // 7.3.48
    static constexpr std::uint8_t kOk = 128;
    static constexpr std::uint8_t kUnsupportedMessage = 136;
    static constexpr std::uint8_t kTransientFailure = 192;
    static constexpr std::uint8_t kTransientNetworkProblem = 195;
    static constexpr std::uint8_t kPermanentFailure = 224;
    static constexpr std::uint8_t kServiceDenied = 225;
    static constexpr std::uint8_t kFormatCorrupt = 226;
    static constexpr std::uint8_t kAddressUnresolved = 227;
    static constexpr std::uint8_t kContentNotAccepted = 229;
    static constexpr std::uint8_t kReplyChargingNotSupported = 233;
    static constexpr std::uint8_t kLackOfPrepaid = 235;
};

struct RetrieveStatus { // 7.3.50
    static constexpr std::uint8_t kOk = 128;
    static constexpr std::uint8_t kTransientFailure = 192;
    static constexpr std::uint8_t kTransientNetworkProblem = 194;
    static constexpr std::uint8_t kServiceDenied = 225;
    static constexpr std::uint8_t kMessageNotFound = 226;
};

struct Status { // 7.3.54
    static constexpr std::uint8_t kExpired = 128;
    static constexpr std::uint8_t kRetrieved = 129;
    static constexpr std::uint8_t kRejected = 130;
    static constexpr std::uint8_t kDeferred = 131;
};

// The words of table "Content-class-value" and "Class-identifier"; "" for a value not in it.
std::string content_class_name(std::uint8_t value);
std::string message_class_name(std::uint8_t value);

class Pdu {
public:
    Pdu() = default;
    explicit Pdu(MessageType type);

    // nullopt: not a PDU. Its message type may still be one that is not known here.
    static std::optional<Pdu> decode(const Bytes& octets);
    // X-Mms-Message-Type, X-Mms-Transaction-Id and X-Mms-MMS-Version first, Content-Type last.
    Bytes encode() const;

    std::uint8_t type() const { return octet(FieldName::kMessageType).value_or(0); }
    std::uint8_t version_major() const; // 0: there is none

    bool has(FieldName name) const { return raw(name) != nullptr; }
    std::optional<std::uint8_t> octet(FieldName name) const; // a one-octet value
    std::optional<std::string> text(FieldName name) const;   // Text-string
    std::optional<std::uint64_t> long_integer(FieldName name) const;
    // Encoded-string-value: UTF-8 and US-ASCII as they are; another character set gives nullopt.
    std::optional<std::string> string(FieldName name) const;
    std::vector<std::string> strings(FieldName name) const; // of a field that may repeat
    // From: the address; "" for the Insert-address-token.
    std::optional<std::string> from() const;
    // Expiry, Delivery-Time: seconds, counted from `now` when relative.
    std::optional<std::uint64_t> time(FieldName name, std::uint64_t now) const;
    // The media type of Content-Type without its parameters, e.g.
    // "application/vnd.wap.multipart.related".
    std::string content_type() const;
    const Bytes& content() const { return content_; }

    void remove(FieldName name);
    Pdu& set_octet(FieldName name, std::uint8_t value);
    Pdu& set_text(FieldName name, const std::string& value);
    Pdu& set_long_integer(FieldName name, std::uint64_t value);
    Pdu& set_string(FieldName name, const std::string& utf8);
    Pdu& set_from(const std::string& address);
    Pdu& set_relative_time(FieldName name, std::uint64_t seconds);
    // Every occurrence of a field of another PDU, as it is there.
    Pdu& copy(const Pdu& other, FieldName name);
    // The Content-Type and the content of another PDU.
    Pdu& set_content_of(const Pdu& other);

private:
    struct Field {
        std::uint8_t name = 0;
        std::string extension; // Token-text of an application header; then `name` is 0
        Bytes value;
    };
    const Bytes* raw(FieldName name) const;
    Pdu& set(FieldName name, Bytes value);

    std::vector<Field> fields_;
    Bytes content_;
};

// The digits of "+15550100/TYPE=PLMN" (chapter 8), with "+". nullopt: another kind of address.
std::optional<std::string> phone_number(const std::string& address);

} // namespace mmsc
