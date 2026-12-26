#include "access_time.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace pcf {

using nlohmann::json;

json AccessTime::decision(const Ue& ue) {
    if (ue.requests.empty()) {
        return nullptr;
    }
    json out{{"asTimeDistInd", false}};
    for (const auto& [id, request] : ue.requests) {
        if (!request.param.value("asTimeDistInd", false)) {
            continue;
        }
        out["asTimeDistInd"] = true;
        const auto budget = request.param.find("uuErrorBudget");
        if (budget != request.param.end() && budget->is_number_integer() &&
            (!out.contains("uuErrorBudget") ||
             budget->get<std::int64_t>() < out.at("uuErrorBudget").get<std::int64_t>())) {
            out["uuErrorBudget"] = *budget;
        }
    }
    return out;
}

std::optional<AccessTime::Update> AccessTime::decide(Ue& ue) {
    auto param = decision(ue);
    if (param == ue.given || ue.associations.empty()) {
        return std::nullopt;
    }
    ue.given = param;
    const auto& [id, uri] = ue.associations.back();
    return Update{.association_id = id, .notification_uri = uri, .param = std::move(param)};
}

void AccessTime::forget_if_empty(const std::string& supi) {
    if (const auto ue = ues_.find(supi);
        ue != ues_.end() && ue->second.associations.empty() && ue->second.requests.empty()) {
        ues_.erase(ue);
    }
}

AccessTime::Associated AccessTime::associated(const std::string& association_id,
                                              const std::string& supi,
                                              std::string notification_uri) {
    const std::lock_guard lock(mutex_);
    supi_of_association_[association_id] = supi;
    auto& ue = ues_[supi];
    ue.associations.emplace_back(association_id, std::move(notification_uri));
    ue.given = decision(ue);
    return {.param = ue.given, .first = ue.associations.size() == 1};
}

void AccessTime::set_notification_uri(const std::string& association_id,
                                      std::string notification_uri) {
    const std::lock_guard lock(mutex_);
    const auto supi = supi_of_association_.find(association_id);
    if (supi == supi_of_association_.end()) {
        return;
    }
    for (auto& [id, uri] : ues_.at(supi->second).associations) {
        if (id == association_id) {
            uri = notification_uri;
        }
    }
}

AccessTime::Ended AccessTime::ended(const std::string& association_id) {
    const std::lock_guard lock(mutex_);
    const auto found = supi_of_association_.find(association_id);
    if (found == supi_of_association_.end()) {
        return {};
    }
    Ended out{.supi = found->second, .last = false, .contexts = {}};
    supi_of_association_.erase(found);
    auto& ue = ues_.at(out.supi);
    std::erase_if(ue.associations, [&](const auto& one) { return one.first == association_id; });
    if (ue.associations.empty()) {
        out.last = true;
        for (auto& [id, request] : ue.requests) {
            supi_of_context_.erase(id);
            out.contexts.emplace_back(id, std::move(request.termination_uri));
        }
        ues_.erase(out.supi);
    }
    return out;
}

bool AccessTime::has_association(const std::string& supi) const {
    const std::lock_guard lock(mutex_);
    const auto ue = ues_.find(supi);
    return ue != ues_.end() && !ue->second.associations.empty();
}

std::optional<AccessTime::Update> AccessTime::set(const std::string& context_id,
                                                  const std::string& supi,
                                                  std::string termination_uri,
                                                  const json& param) {
    if (!param.is_object()) {
        return remove(context_id);
    }
    const std::lock_guard lock(mutex_);
    supi_of_context_[context_id] = supi;
    auto& ue = ues_[supi];
    ue.requests[context_id] = {.termination_uri = std::move(termination_uri), .param = param};
    return decide(ue);
}

std::optional<AccessTime::Update> AccessTime::remove(const std::string& context_id) {
    const std::lock_guard lock(mutex_);
    const auto found = supi_of_context_.find(context_id);
    if (found == supi_of_context_.end()) {
        return std::nullopt;
    }
    const auto supi = found->second;
    supi_of_context_.erase(found);
    auto& ue = ues_.at(supi);
    ue.requests.erase(context_id);
    auto update = decide(ue);
    forget_if_empty(supi);
    return update;
}

} // namespace pcf
