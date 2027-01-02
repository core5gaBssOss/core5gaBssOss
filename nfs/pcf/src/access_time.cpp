#include "access_time.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace pcf {

using nlohmann::json;

AccessTime::AccessTime(nf_config::StateMap* state) : ues_(state) {
    for (const auto& [supi, ue] : ues_) {
        for (const auto& [id, uri] : ue.associations) {
            supi_of_association_[id] = supi;
        }
        for (const auto& [id, request] : ue.requests) {
            supi_of_context_[id] = supi;
        }
    }
}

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

AccessTime::Ue AccessTime::of(const std::string& supi) const {
    const auto ue = ues_.find(supi);
    return ue == ues_.end() ? Ue{} : ue->second;
}

void AccessTime::keep(const std::string& supi, Ue ue) {
    if (ue.associations.empty() && ue.requests.empty()) {
        ues_.erase(supi);
    } else {
        ues_.put(supi, std::move(ue));
    }
}

AccessTime::Associated AccessTime::associated(const std::string& association_id,
                                              const std::string& supi,
                                              std::string notification_uri) {
    const std::lock_guard lock(mutex_);
    supi_of_association_[association_id] = supi;
    auto ue = of(supi);
    ue.associations.emplace_back(association_id, std::move(notification_uri));
    ue.given = decision(ue);
    Associated out{.param = ue.given, .first = ue.associations.size() == 1};
    keep(supi, std::move(ue));
    return out;
}

void AccessTime::set_notification_uri(const std::string& association_id,
                                      std::string notification_uri) {
    const std::lock_guard lock(mutex_);
    const auto supi = supi_of_association_.find(association_id);
    if (supi == supi_of_association_.end()) {
        return;
    }
    auto ue = of(supi->second);
    for (auto& [id, uri] : ue.associations) {
        if (id == association_id) {
            uri = notification_uri;
        }
    }
    keep(supi->second, std::move(ue));
}

AccessTime::Ended AccessTime::ended(const std::string& association_id) {
    const std::lock_guard lock(mutex_);
    const auto found = supi_of_association_.find(association_id);
    if (found == supi_of_association_.end()) {
        return {};
    }
    Ended out{.supi = found->second, .last = false, .contexts = {}};
    supi_of_association_.erase(found);
    auto ue = of(out.supi);
    std::erase_if(ue.associations, [&](const auto& one) { return one.first == association_id; });
    if (ue.associations.empty()) {
        out.last = true;
        for (auto& [id, request] : ue.requests) {
            supi_of_context_.erase(id);
            out.contexts.emplace_back(id, std::move(request.termination_uri));
        }
        ue.requests.clear();
    }
    keep(out.supi, std::move(ue));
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
    auto ue = of(supi);
    ue.requests[context_id] = {.termination_uri = std::move(termination_uri), .param = param};
    auto update = decide(ue);
    keep(supi, std::move(ue));
    return update;
}

std::optional<AccessTime::Update> AccessTime::remove(const std::string& context_id) {
    const std::lock_guard lock(mutex_);
    const auto found = supi_of_context_.find(context_id);
    if (found == supi_of_context_.end()) {
        return std::nullopt;
    }
    const auto supi = found->second;
    supi_of_context_.erase(found);
    auto ue = of(supi);
    ue.requests.erase(context_id);
    auto update = decide(ue);
    keep(supi, std::move(ue));
    return update;
}

} // namespace pcf
