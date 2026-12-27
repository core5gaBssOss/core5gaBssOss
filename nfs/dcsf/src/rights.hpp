#pragma once

// ADR-0925: what the DCSF knows of a user's data channels, and what follows for an offer.
//
// TS 23.228 V19.8.0 AC.3: the DCSF's service data may be repository data of the HSS, and what is in
// them is out of the scope of 3GPP. Here it is a JSON object, base64 in RepositoryData.serviceData:
//
//   {"bootstrap": true, "allApplications": false, "applications": ["game-1"]}
//
// A name that is not there means no.

#include <nlohmann/json.hpp>

#include <optional>
#include <set>
#include <string>

namespace dcsf {

struct Rights {
    bool bootstrap = false;        // the channels by which a phone loads its applications
    bool all_applications = false; // any application data channel, one without a name too
    std::set<std::string> applications;
};

std::optional<Rights> parse_rights(const std::string& service_data);

// The mediaId of each data channel media description that the rights do not cover. A description
// with several streams is refused if one of them is. `media_info_list` is the mediaInfoList of
// TS29175_Nimsas_SessionEventControl.yaml.
std::set<std::string> refused_media(const Rights& rights, const nlohmann::json& media_info_list);

// The user whose IMS AS sent the notification: the calling one of an originating session, the
// called one of a terminating session. Empty: not said.
std::string served_user(const nlohmann::json& notification);

// The NF instance ID in a User-Agent "IMS_AS-<nfInstanceId>" (TS 29.500 5.2.2.2). Empty: not said.
std::string ims_as_instance(const std::string& user_agent);

} // namespace dcsf
