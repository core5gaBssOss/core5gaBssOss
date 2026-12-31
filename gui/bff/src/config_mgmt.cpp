#include "config_mgmt.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "nf_config/node_agent.hpp"
#include "util.hpp"

namespace oam_gui_bff {

using nlohmann::json;
namespace fs = std::filesystem;

namespace {

bool safe_name(const std::string& nf) {
    if (nf.empty() || nf.size() > 64)
        return false;
    for (const char c : nf) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'))
            return false;
    }
    return true;
}

std::optional<json> read_json(const fs::path& p) {
    std::ifstream in(p);
    if (!in)
        return std::nullopt;
    try {
        return std::optional<json>(json::parse(in));
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool type_ok(const std::string& t, const json& v) {
    if (t == "integer")
        return v.is_number_integer();
    if (t == "number")
        return v.is_number();
    if (t == "string")
        return v.is_string();
    if (t == "boolean")
        return v.is_boolean();
    if (t == "object")
        return v.is_object();
    if (t == "array")
        return v.is_array();
    return true;
}

void check_value(const json& s,
                 const json& v,
                 const std::string& at,
                 std::vector<std::string>& errs) {
    if (s.contains("enum")) {
        const auto& allowed = s["enum"];
        if (std::find(allowed.begin(), allowed.end(), v) == allowed.end()) {
            errs.push_back(at + ": must be one of the listed values");
        }
    }
    if (s.contains("oneOf")) { // a list of values with titles; any other oneOf is not checked
        const auto& options = s["oneOf"];
        const auto is_const = [](const json& o) { return o.is_object() && o.contains("const"); };
        if (std::all_of(options.begin(), options.end(), is_const) &&
            std::none_of(
                options.begin(), options.end(), [&](const json& o) { return o["const"] == v; })) {
            errs.push_back(at + ": must be one of the listed values");
        }
    }
    if (v.is_string()) {
        const auto text = v.get<std::string>();
        if (text.size() < s.value("minLength", std::size_t{0})) {
            errs.push_back(at + ": must not be empty");
        }
        if (s.contains("pattern") &&
            !std::regex_search(text, std::regex(s["pattern"].get<std::string>()))) {
            errs.push_back(at + ": does not match " + s["pattern"].get<std::string>());
        }
    }
    if (v.is_number()) {
        const auto n = v.get<double>();
        if ((s.contains("minimum") && n < s["minimum"].get<double>()) ||
            (s.contains("maximum") && n > s["maximum"].get<double>()) ||
            (s.contains("exclusiveMinimum") && s["exclusiveMinimum"].is_number() &&
             n <= s["exclusiveMinimum"].get<double>())) {
            errs.push_back(at + ": out of range");
        }
    }
}

// x-ascending / x-unique: a rule between the items of an array that the component enforces when it
// starts. Checked here so that an approved change cannot stop the component from starting.
void check_items(const json& s,
                 const json& v,
                 const std::string& at,
                 std::vector<std::string>& errs) {
    if (v.size() < s.value("minItems", std::size_t{0})) {
        errs.push_back(at + ": needs at least " + s["minItems"].dump());
    }
    if (s.contains("maxItems") && v.size() > s["maxItems"].get<std::size_t>()) {
        errs.push_back(at + ": at most " + s["maxItems"].dump());
    }
    const auto field = [](const json& item, const std::string& key) {
        return item.is_object() ? item.value(key, json()) : json();
    };
    const auto ascending = s.value("x-ascending", "");
    const auto unique = s.value("x-unique", "");
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (!ascending.empty()) {
            const auto before = field(v[i - 1], ascending);
            const auto here = field(v[i], ascending);
            if (before.is_number() && here.is_number() && before >= here) {
                errs.push_back(at + ": " + ascending + " must rise from entry to entry");
            }
        }
        if (!unique.empty()) {
            const auto here = field(v[i], unique);
            for (std::size_t j = 0; j < i; ++j) {
                if (!here.is_null() && field(v[j], unique) == here) {
                    errs.push_back(at + ": " + unique + " is used twice");
                    break;
                }
            }
        }
    }
}

void check(const json& s, const json& v, const std::string& path, std::vector<std::string>& errs) {
    if (v.is_null() && s.value("nullable", false))
        return;
    if (s.contains("type") && !type_ok(s["type"].get<std::string>(), v)) {
        errs.push_back((path.empty() ? "<root>" : path) + ": must be " +
                       s["type"].get<std::string>());
        return;
    }
    const std::string at = path.empty() ? "<root>" : path;
    check_value(s, v, at, errs);
    const auto extra = s.find("additionalProperties");
    const bool is_map = extra != s.end() && extra->is_object();
    if (v.is_object() && (s.contains("properties") || is_map)) {
        const auto props = s.value("properties", json::object());
        for (const auto& r : s.value("required", json::array())) {
            // A node's own address can come from its environment, as the pod's in Kubernetes.
            if (!v.contains(r.get<std::string>()) &&
                !(path.empty() && nf_config::is_local(r.get<std::string>()))) {
                errs.push_back((path.empty() ? "" : path + ".") + r.get<std::string>() +
                               ": required");
            }
        }
        for (const auto& [k, sub] : v.items()) {
            if (k.starts_with("//")) {
                continue; // a comment
            }
            const std::string p = path.empty() ? k : path + "." + k;
            if (!props.contains(k)) {
                if (is_map) {
                    check(*extra, sub, p, errs);
                } else if (extra != s.end() && *extra == false) {
                    errs.push_back(p + ": not a key of this component's configuration");
                }
                continue;
            }
            check(props[k], sub, p, errs);
        }
    }
    if (v.is_array())
        check_items(s, v, at, errs);
    if (v.is_array() && s.contains("items")) {
        for (std::size_t i = 0; i < v.size(); ++i) {
            check(s["items"], v[i], path + "[" + std::to_string(i) + "]", errs);
        }
    }
}

// `other` is the document the credentials are compared with. Entries of an array can have moved,
// and an entry must never take the credential of another one: `other` is followed into an array
// only where the schema names what identifies an entry (x-unique), to the entry with that same
// value.
const json* same_entry(const json& s, const json& item, const json* other) {
    const auto id = s.value("x-unique", "");
    if (id.empty() || other == nullptr || !other->is_array() || !item.is_object() ||
        !item.contains(id)) {
        return nullptr;
    }
    const json* found = nullptr;
    for (const auto& candidate : *other) {
        if (candidate.is_object() && candidate.contains(id) && candidate[id] == item[id]) {
            if (found != nullptr) {
                return nullptr;
            }
            found = &candidate;
        }
    }
    return found;
}

template <typename Fn> void each_credential(const json& s, json& v, const json* other, Fn&& fn) {
    if (v.is_array() && s.contains("items")) {
        for (auto& item : v)
            each_credential(s["items"], item, same_entry(s, item, other), fn);
        return;
    }
    if (!v.is_object() || !s.contains("properties"))
        return;
    for (const auto& [k, sub] : s["properties"].items()) {
        if (!v.contains(k))
            continue;
        const json* o =
            (other && other->is_object() && other->contains(k)) ? &(*other)[k] : nullptr;
        if (sub.value("x-sensitivity", "") == "credential") {
            fn(v[k], o);
        } else {
            each_credential(sub, v[k], o, fn);
        }
    }
}

} // namespace

CentralSettings::Answer
CentralSettings::ask(const std::string& method, const std::string& path, const json& body) {
    Answer out;
    for (const auto& base : base_urls_) {
        sbi_core::http2::ClientRequest request{.method = method,
                                               .url = base + "/node-config/v1/nodes" + path};
        request.timeout = std::chrono::seconds(5);
        if (!body.is_null()) {
            request.headers.emplace("content-type", "application/json");
            request.body = body.dump();
        }
        const auto answer = client_.send(request);
        if (!answer) {
            spdlog::warn("oam-gui-bff: node-config at {}: {}", base, answer.error());
            continue;
        }
        out = {answer->status, json::parse(answer->body, nullptr, false)};
        if (answer->status < 500) {
            break;
        }
    }
    return out;
}

NfConfigManager::NfConfigManager(std::string config_dir,
                                 std::string schema_dir,
                                 std::set<std::string> editable,
                                 CentralSettings* central)
    : config_dir_(std::move(config_dir)), schema_dir_(std::move(schema_dir)),
      editable_(std::move(editable)), central_(central) {}

std::vector<std::string> NfConfigManager::components() const {
    constexpr std::string_view kEnd = ".schema.json";
    std::vector<std::string> out;
    for (const auto& file : fs::directory_iterator(schema_dir_)) {
        const auto name = file.path().filename().string();
        if (name.ends_with(kEnd) && name != "node-config.schema.json") { // it cannot ask itself
            out.push_back(name.substr(0, name.size() - kEnd.size()));
        }
    }
    std::ranges::sort(out);
    return out;
}

std::string NfConfigManager::component_of(const std::string& node) const {
    for (auto name = node; safe_name(name);) {
        if (fs::exists(fs::path(schema_dir_) / (name + ".schema.json"))) {
            return name;
        }
        const auto dash = name.rfind('-');
        if (dash == std::string::npos) {
            break;
        }
        name.resize(dash);
    }
    return node;
}

std::optional<json> NfConfigManager::schema(const std::string& nf) const {
    if (!safe_name(nf))
        return std::nullopt;
    return read_json(fs::path(schema_dir_) / (component_of(nf) + ".schema.json"));
}

std::optional<NfConfigManager::Current> NfConfigManager::current(const std::string& nf) const {
    if (!safe_name(nf))
        return std::nullopt;
    if (central_ != nullptr) {
        auto answer = central_->ask("GET", "/" + nf);
        if (answer.status == 200 && answer.body.is_object()) {
            auto content = answer.body.at("settings");
            content.erase("node_config_base_url"); // no setting of the component
            content.erase("node_config_certs_dir");
            return Current{std::move(content), answer.body.at("version").get<int>()};
        }
        if (answer.status != 404) {
            throw std::runtime_error("the node-config service does not answer");
        }
    }
    auto file = read_json(fs::path(config_dir_) / (nf + ".json"));
    return file ? std::optional{Current{std::move(*file), std::nullopt}} : std::nullopt;
}

std::vector<std::string> NfConfigManager::validate(const json& schema, const json& doc) {
    std::vector<std::string> errs;
    check(schema, doc, "", errs);
    json copy = doc;
    each_credential(schema, copy, nullptr, [&errs](json& v, const json*) {
        if (v.is_string() && v.get<std::string>() == kCredentialMask) {
            errs.push_back("a masked value has no stored value to keep: enter it");
        }
    });
    return errs;
}

std::vector<std::string>
NfConfigManager::locked_changes(const json& schema, const json& proposed, const json& current) {
    std::vector<std::string> out;
    const auto props = schema.value("properties", json::object()); // items() refers to it
    for (const auto& [key, prop] : props.items()) {
        if (prop.contains("x-locked") &&
            proposed.value(key, json()) != current.value(key, json())) {
            out.push_back(key + ": " + prop["x-locked"].get<std::string>());
        }
    }
    return out;
}

json NfConfigManager::mask(const json& schema, json doc) {
    each_credential(schema, doc, nullptr, [](json& v, const json*) {
        if (v.is_string())
            v = kCredentialMask;
    });
    return doc;
}

json NfConfigManager::unmask_unchanged(const json& schema, json proposed, const json& current) {
    each_credential(schema, proposed, &current, [](json& v, const json* cur) {
        if (v.is_string() && v.get<std::string>() == kCredentialMask && cur != nullptr)
            v = *cur;
    });
    return proposed;
}

void NfConfigManager::apply(const std::string& nf,
                            const json& content,
                            std::optional<int> version,
                            const std::string& by) const {
    if (!safe_name(nf))
        throw std::runtime_error("invalid component name");
    if (central_ != nullptr) {
        if (!version) {
            throw std::runtime_error("this node has never started: it has no settings to change");
        }
        const auto answer = central_->ask(
            "PUT", "/" + nf, {{"settings", content}, {"version", *version}, {"by", by}});
        if (answer.status != 200) {
            throw std::runtime_error(
                answer.status == 0 || !answer.body.is_object()
                    ? "the node-config service does not answer"
                    : answer.body.value("detail", "the node-config service refused"));
        }
        return;
    }
    const fs::path target = fs::path(config_dir_) / (nf + ".json");
    const fs::path tmp = fs::path(config_dir_) / ("." + nf + ".json." + random_token(6));
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out)
            throw std::runtime_error("cannot write the configuration file");
        out << content.dump(2) << "\n";
        out.flush();
        if (!out)
            throw std::runtime_error("cannot write the configuration file");
    }
    std::error_code ec;
    fs::rename(tmp, target, ec); // atomic on the same filesystem
    if (ec) {
        fs::remove(tmp, ec);
        throw std::runtime_error("cannot replace the configuration file");
    }
}

} // namespace oam_gui_bff
