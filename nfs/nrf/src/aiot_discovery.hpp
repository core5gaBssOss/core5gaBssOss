#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>

// AIOTF discovery by AIoT area (ADR-0797): the aiot-area-ids query parameter of
// TS29510_Nnrf_NFDiscovery.yaml (TS 29.510 V19.8.0 table 6.2.3.2.3.1-1, feature Query-AIoT),
// matched against NFProfile.aiotfInfoList (map of AiotfInfo, AiotfInfo.aiotAreaIDList), for
// TS 23.369 V19.5.0 5.3.1 "the NRF returning AIOTF instance(s) that match the provided Target Area
// information". Private to nfs/nrf.
namespace nrf {

// Parses the aiot-area-ids value as a JSON array of AiotAreaId (TS 29.501 V19.5.0 5.3.13: arrays
// of JSON objects in a query use the JSON syntax). The REL-19 YAML declares the parameter
// style: form, explode: false, which OpenAPI does not define for objects; ADR-0797 records the
// conflict. Returns nullopt, with `why` set, for anything that is not a non-empty array of objects
// each carrying the required plmnId (mcc, mnc) and aiotAreaCode (^[A-Fa-f0-9]{6}$).
std::optional<nlohmann::json> parse_aiot_area_ids(const std::string& value, std::string& why);

// True when every requested AiotAreaId is in the union of aiotAreaIDList over the profile's
// aiotfInfoList entries. "All listed areas" is this project's reading of TS 29.510's "the list of
// Area IDs that is required to be supported by the AIOTF to be discovered" (ADR-0797). Equality:
// plmnId mcc and mnc, nid (both absent, or equal ignoring hex case) and aiotAreaCode (ignoring hex
// case). A profile without aiotfInfoList matches nothing.
bool profile_serves_aiot_areas(const nlohmann::json& profile, const nlohmann::json& area_ids);

} // namespace nrf
