#pragma once

#include <string>
#include <unordered_map>

namespace nrf {

// application/x-www-form-urlencoded: splits on '&' and '=', percent-decodes names and values.
std::unordered_map<std::string, std::string> parse_form_urlencoded(const std::string& body);

} // namespace nrf
