#include "gnb_association_registry.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace amf::ngap {

namespace {

std::string key_of(const std::vector<std::uint8_t>& gnb_id) {
    return std::string(gnb_id.begin(), gnb_id.end());
}

bool send_on(GnbAssociation& assoc, const std::vector<std::uint8_t>& pdu_bytes) {
    const std::lock_guard lock(assoc.send_mutex);
    if (assoc.socket == nullptr) {
        return false;
    }
    assoc.socket->send(pdu_bytes);
    return true;
}

// Whoever still holds the entry finds it closed.
void close(GnbAssociation& assoc) {
    const std::lock_guard lock(assoc.send_mutex);
    assoc.socket = nullptr;
}

} // namespace

void GnbAssociationRegistry::register_gnb(const std::vector<std::uint8_t>& gnb_id,
                                          ngap_core::SctpSocket* socket,
                                          RanNodeInfo node) {
    auto assoc = std::make_shared<GnbAssociation>();
    assoc->node = std::move(node);
    assoc->socket = socket;
    std::shared_ptr<GnbAssociation> replaced;
    {
        const std::lock_guard lock(registry_mutex_);
        auto& known = associations_[key_of(gnb_id)];
        replaced = std::exchange(known, std::move(assoc));
    }
    if (replaced != nullptr) {
        close(*replaced);
    }
}

void GnbAssociationRegistry::unregister_gnb(const std::vector<std::uint8_t>& gnb_id,
                                            const ngap_core::SctpSocket* socket) {
    std::shared_ptr<GnbAssociation> gone;
    {
        const std::lock_guard lock(registry_mutex_);
        const auto it = associations_.find(key_of(gnb_id));
        if (it == associations_.end()) {
            return;
        }
        {
            const std::lock_guard send_lock(it->second->send_mutex);
            if (it->second->socket != socket) {
                return; // the gNB has a new association already
            }
        }
        gone = std::move(it->second);
        associations_.erase(it);
    }
    close(*gone);
}

std::shared_ptr<GnbAssociation>
GnbAssociationRegistry::find(const std::vector<std::uint8_t>& gnb_id) {
    const std::lock_guard lock(registry_mutex_);
    const auto it = associations_.find(key_of(gnb_id));
    return it == associations_.end() ? nullptr : it->second;
}

std::optional<std::vector<std::uint8_t>>
GnbAssociationRegistry::send_and_await_reply(const std::vector<std::uint8_t>& gnb_id,
                                             std::uint64_t amf_ue_id,
                                             const std::vector<std::uint8_t>& pdu_bytes,
                                             std::chrono::milliseconds timeout) {
    const auto assoc = find(gnb_id);
    if (assoc == nullptr) {
        return std::nullopt;
    }
    {
        const std::lock_guard lock(assoc->reply_mutex);
        assoc->replies[amf_ue_id].reset();
    }
    const bool sent = send_on(*assoc, pdu_bytes);

    std::unique_lock lock(assoc->reply_mutex);
    if (sent) {
        assoc->reply_cv.wait_for(
            lock, timeout, [&] { return assoc->replies[amf_ue_id].has_value(); });
    }
    auto reply = std::move(assoc->replies[amf_ue_id]);
    assoc->replies.erase(amf_ue_id);
    return reply;
}

bool GnbAssociationRegistry::deliver_reply_if_pending(const std::vector<std::uint8_t>& gnb_id,
                                                      std::uint64_t amf_ue_id,
                                                      std::vector<std::uint8_t> reply_bytes) {
    const auto assoc = find(gnb_id);
    if (assoc == nullptr) {
        return false;
    }
    const std::lock_guard lock(assoc->reply_mutex);
    const auto it = assoc->replies.find(amf_ue_id);
    if (it == assoc->replies.end()) {
        return false;
    }
    it->second = std::move(reply_bytes);
    assoc->reply_cv.notify_all();
    return true;
}

bool GnbAssociationRegistry::send(const std::vector<std::uint8_t>& gnb_id,
                                  const std::vector<std::uint8_t>& pdu_bytes) {
    const auto assoc = find(gnb_id);
    return assoc != nullptr && send_on(*assoc, pdu_bytes);
}

std::vector<nlohmann::json> GnbAssociationRegistry::areas() {
    const std::lock_guard lock(registry_mutex_);
    std::vector<nlohmann::json> out;
    for (const auto& [id, assoc] : associations_) {
        out.insert(out.end(), assoc->node.areas.begin(), assoc->node.areas.end());
    }
    return out;
}

std::size_t GnbAssociationRegistry::send_to_all(const std::vector<std::uint8_t>& pdu_bytes) {
    return send_to([](const RanNodeInfo&) { return true; }, pdu_bytes);
}

std::size_t GnbAssociationRegistry::send_to(const std::function<bool(const RanNodeInfo&)>& wanted,
                                            const std::vector<std::uint8_t>& pdu_bytes) {
    std::vector<std::shared_ptr<GnbAssociation>> targets;
    {
        const std::lock_guard lock(registry_mutex_);
        targets.reserve(associations_.size());
        for (const auto& [id, assoc] : associations_) {
            if (wanted(assoc->node)) {
                targets.push_back(assoc);
            }
        }
    }
    std::size_t sent = 0;
    for (const auto& assoc : targets) {
        try {
            sent += send_on(*assoc, pdu_bytes) ? 1 : 0;
        } catch (const std::exception& e) { // one that has just gone must not cost the others
            spdlog::warn("amf-ngap: nothing sent to gNB {}: {}", assoc->node.id.dump(), e.what());
        }
    }
    return sent;
}

} // namespace amf::ngap
