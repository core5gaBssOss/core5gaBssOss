#pragma once

// ADR-0905, N18: a copy of each registered UE's context in the UDSF
// (TS 23.501 5.21.2.2.1, 5.21.2.3; TS 29.598 Nudsf_DataRepository,
// TS29598_Nudsf_DataRepository.yaml). When an AMF is gone, another one of its set finds the UE
// there by its 5G-GUTI. The copy is encrypted: the UDSF never sees keys.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/multipart.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tl/expected.hpp>

#include "aka_crypto/aead.hpp"
#include "ue_context_transfer.hpp"

namespace amf {

// The `context_backup` setting.
struct ContextBackupSettings {
    bool enabled = false;
    std::string udsf_base_url;
    std::string realm_id;
    std::string storage_id;
    std::string kek_file; // 64 hexadecimal digits, the same at every AMF of the set
    std::chrono::seconds ttl{86400};
    std::chrono::milliseconds timeout{1000};
};
tl::expected<ContextBackupSettings, std::string>
parse_context_backup(const nlohmann::json& setting);

// What is kept of a UE.
struct UeCopy {
    std::string guti_id;       // ue_context_id()
    nlohmann::json ue_context; // ue_context_for_transfer()
};

// The parts of the Record (RecordMeta, one Block), and back. `amf`: who wrote it.
std::optional<sbi_core::multipart::Encoded>
encode_ue_record(const aka_crypto::Aes256Key& key,
                 const UeCopy& copy,
                 const std::string& amf,
                 std::chrono::system_clock::time_point ttl);
tl::expected<TransferredUe, std::string> read_ue_record(const aka_crypto::Aes256Key& key,
                                                        const std::string& content_type,
                                                        const std::string& body);

class UeContextBackup {
public:
    struct Now {                    // of one UE
        bool registered = false;    // no: its copy goes
        std::optional<UeCopy> copy; // none: not complete yet
    };
    using Look = std::function<Now(const std::string& supi)>;

    // `amf`: this AMF's name in the records. `look` is called on this object's thread.
    UeContextBackup(ContextBackupSettings settings,
                    const aka_crypto::Aes256Key& key,
                    std::string amf,
                    sbi_core::http2::TlsConfig tls,
                    Look look);
    ~UeContextBackup();
    UeContextBackup(const UeContextBackup&) = delete;
    UeContextBackup& operator=(const UeContextBackup&) = delete;

    // The UE's context changed. Returns at once; the copy is written a moment later, once for
    // several changes.
    void changed(const std::string& supi);
    // The copy of the UE with this 5G-GUTI, written by any AMF.
    tl::expected<TransferredUe, std::string> find(const std::string& guti_id);

private:
    using Clock = std::chrono::steady_clock;

    void run(const std::stop_token& stop);
    bool store(const std::string& supi, const UeCopy& copy);
    bool remove(const std::string& supi);
    std::string records() const;

    const ContextBackupSettings settings_;
    const aka_crypto::Aes256Key key_;
    const std::string amf_;
    const Look look_;
    sbi_core::http2::Client client_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::multimap<Clock::time_point, std::string> due_;
    std::set<std::string> waiting_; // the SUPIs in due_
    std::jthread thread_;           // last member
};

} // namespace amf
