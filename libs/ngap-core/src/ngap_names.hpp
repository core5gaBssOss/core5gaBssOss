#pragma once

#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

extern "C" {
#include <constr_TYPE.h>
}

// Filled by tools/ngap/gen_message_names.py.
namespace ngap::names {

struct Message {
    long procedure_code;
    int kind; // as NGAP_PDU_PR: 1 initiating, 2 successful, 3 unsuccessful
    std::string_view name;
};
struct Element {
    std::string_view name; // without "id-"
    const asn_TYPE_descriptor_t* type;
    bool packed; // OCTET STRING (CONTAINING type)
};

extern const std::vector<Message> kMessages;
extern const std::map<long, Element> kElements;
extern const std::set<std::pair<std::string_view, long>> kElementsOf;             // by message
extern const std::map<std::string_view, const asn_TYPE_descriptor_t*> kContained; // by member

} // namespace ngap::names
