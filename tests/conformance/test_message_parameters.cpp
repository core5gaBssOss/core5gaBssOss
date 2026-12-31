// ADR-1051: the console offers the messages and parameters that the program can read. They are in
// gui/schema-gen/message-parameters.json, which this test compares with the program. To write it:
// UPDATE_MESSAGE_PARAMETERS=1 ./test_ims_sip --gtest_filter='MessageParameters.*'

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "ims_sip/sip_json.hpp"
#include "nas_json/nas_json.hpp"
#include "ngap_core/ngap_json.hpp"
#include "pfcp_core/pfcp_json.hpp"

#include <gtest/gtest.h>

using nlohmann::json;

namespace {

struct Protocol {
    json parameters;
    std::function<std::optional<std::string>(const std::string&, const std::string&)> unknown;
};

const std::map<std::string, Protocol>& protocols() {
    static const std::map<std::string, Protocol> all{
        {"NGAP", {ngap::parameters(), ngap::unknown_parameter}},
        {"NAS", {nas_json::parameters(), nas_json::unknown_parameter}},
        {"PFCP", {pfcp_core::parameters(), pfcp_core::unknown_parameter}},
        {"SIP", {ims_sip::parameters(), ims_sip::unknown_parameter}}};
    return all;
}

} // namespace

TEST(MessageParameters, TheConsoleHasThoseOfTheProgram) {
    json now = json::object();
    for (const auto& [name, protocol] : protocols()) {
        now[name] = protocol.parameters;
    }
    if (std::getenv("UPDATE_MESSAGE_PARAMETERS") != nullptr) {
        std::ofstream(MESSAGE_PARAMETERS) << now.dump(1) << "\n";
    }
    std::ifstream in(MESSAGE_PARAMETERS);
    const auto known = json::parse(in, nullptr, false);
    EXPECT_TRUE(known == now) << "stale: the first lines of this file say how to write it";
}

// Each one that is offered is one that the program takes.
TEST(MessageParameters, EachOneOfferedIsTaken) {
    for (const auto& [name, protocol] : protocols()) {
        const auto& types = protocol.parameters.at("types");
        std::size_t count = 0;
        for (const auto& [message, type] : protocol.parameters.at("messages").items()) {
            const std::function<void(const std::string&, const json&, int)> look =
                [&](const std::string& path, const json& of, int depth) {
                    if (of.is_null()) {
                        ++count;
                        const auto unknown = protocol.unknown(message, path);
                        EXPECT_FALSE(unknown.has_value())
                            << name << " " << message << path << ": " << *unknown;
                        return;
                    }
                    ASSERT_TRUE(types.contains(of)) << name << " " << of;
                    for (const auto& [member, inside] : types.at(of).items()) {
                        if (depth < 4) {
                            look(path + "/" + member, inside, depth + 1);
                        }
                    }
                };
            look("", type, 0);
        }
        EXPECT_GT(count, 100u) << name;
    }
}
