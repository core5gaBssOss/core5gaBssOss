#include "capif_store.hpp"

#include <iterator>

namespace capif {

namespace {

const std::string kDomPrefix = "capif:provdom:";
const std::string kFuncPrefix = "capif:provfunc:";
const std::string kInvokerPrefix = "capif:invoker:";
const std::string kRegSecPrefix = "capif:provdom-regsec:";
const std::string kDomSet = "capif:provdoms";
const std::string kInvokerSet = "capif:invokers";
const std::string kApiPrefix = "capif:svcapi:";
const std::string kApiSet = "capif:svcapis";
const std::string kSecCtxPrefix = "capif:secctx:";
const std::string kRevokedPrefix = "capif:revoked:";
const std::string kSharedPrefix = "capif:shared:";
const std::string kForeignPrefix = "capif:foreign:";
const std::string kForeignSet = "capif:foreigns";
const std::string kConsentPrefix = "capif:consent:";
const std::string kCodePrefix = "capif:code:";
const std::string kOwnerTokenPrefix = "capif:owner-tokens:";
const std::string kEventPrefix = "capif:evsub:";
const std::string kEventReportsPrefix = "capif:evsub-reports:";
const std::string kEventSet = "capif:evsubs";
const std::string kLogs = "capif:logs";
const std::string kPolicyPrefix = "capif:acp:";

std::optional<nlohmann::json> document(sw::redis::Redis& redis, const std::string& key) {
    const auto v = redis.get(key);
    if (!v) {
        return std::nullopt;
    }
    auto j = nlohmann::json::parse(*v, nullptr, false);
    if (j.is_discarded()) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(std::move(j));
}

// Every document whose ID is in `set`.
std::vector<nlohmann::json> documents(sw::redis::Redis& redis,
                                      const std::string& set,
                                      const std::string& prefix) {
    std::vector<std::string> ids;
    redis.smembers(set, std::back_inserter(ids));
    std::vector<nlohmann::json> out;
    if (ids.empty()) {
        return out;
    }
    std::vector<std::string> keys;
    keys.reserve(ids.size());
    for (const auto& id : ids) {
        keys.push_back(prefix + id);
    }
    std::vector<sw::redis::OptionalString> values;
    redis.mget(keys.begin(), keys.end(), std::back_inserter(values));
    for (const auto& v : values) {
        if (v) {
            auto j = nlohmann::json::parse(*v, nullptr, false);
            if (!j.is_discarded()) {
                out.push_back(std::move(j));
            }
        }
    }
    return out;
}

// KEYS[1] the ID set, KEYS[2] the document key. ARGV[1] the limit, ARGV[2] the ID, ARGV[3] the
// document. The count and the writes run as one script, so concurrent creates cannot both pass a
// limit that leaves room for one.
const std::string kCreate = R"lua(
if redis.call('SCARD', KEYS[1]) >= tonumber(ARGV[1]) then return 0 end
redis.call('SADD', KEYS[1], ARGV[2])
redis.call('SET', KEYS[2], ARGV[3])
return 1
)lua";

// KEYS[1] the document key. ARGV[1] the function key prefix, ARGV[2] the domain ID, ARGV[3] the
// document, ARGV[4..] the function IDs. Replaces the document and the domain's function index:
// entries that point at this domain and are not listed any more are removed.
const std::string kReplaceDomain = R"lua(
local old = redis.call('GET', KEYS[1])
if not old then return 0 end
local ok, doc = pcall(cjson.decode, old)
if ok and type(doc) == 'table' and type(doc.apiProvFuncs) == 'table' then
  for _, f in ipairs(doc.apiProvFuncs) do
    if type(f) == 'table' and type(f.apiProvFuncId) == 'string' then
      local k = ARGV[1] .. f.apiProvFuncId
      if redis.call('GET', k) == ARGV[2] then redis.call('DEL', k) end
    end
  end
end
redis.call('SET', KEYS[1], ARGV[3])
for i = 4, #ARGV do redis.call('SET', ARGV[1] .. ARGV[i], ARGV[2]) end
return 1
)lua";

// KEYS[1] the document key, KEYS[2] the ID set, KEYS[3] the sealed regSec key. ARGV[1] the
// function key prefix, ARGV[2] the ID.
const std::string kDeleteDomain = R"lua(
local old = redis.call('GET', KEYS[1])
if not old then return 0 end
local ok, doc = pcall(cjson.decode, old)
if ok and type(doc) == 'table' and type(doc.apiProvFuncs) == 'table' then
  for _, f in ipairs(doc.apiProvFuncs) do
    if type(f) == 'table' and type(f.apiProvFuncId) == 'string' then
      local k = ARGV[1] .. f.apiProvFuncId
      if redis.call('GET', k) == ARGV[2] then redis.call('DEL', k) end
    end
  end
end
redis.call('DEL', KEYS[1])
redis.call('DEL', KEYS[3])
redis.call('SREM', KEYS[2], ARGV[2])
return 1
)lua";

} // namespace

bool CapifStore::create_provider_domain(const std::string& dom_id,
                                        const nlohmann::json& doc,
                                        const std::vector<std::string>& func_ids) {
    const std::vector<std::string> keys{kDomSet, kDomPrefix + dom_id};
    const std::vector<std::string> args{std::to_string(max_provider_domains_), dom_id, doc.dump()};
    if (redis_->eval<long long>(kCreate, keys.begin(), keys.end(), args.begin(), args.end()) != 1) {
        return false;
    }
    for (const auto& f : func_ids) {
        redis_->set(kFuncPrefix + f, dom_id);
    }
    return true;
}

std::optional<nlohmann::json> CapifStore::provider_domain(const std::string& dom_id) {
    const auto v = redis_->get(kDomPrefix + dom_id);
    if (!v) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(nlohmann::json::parse(*v, nullptr, false));
}

bool CapifStore::replace_provider_domain(const std::string& dom_id,
                                         const nlohmann::json& doc,
                                         const std::vector<std::string>& func_ids) {
    const std::vector<std::string> keys{kDomPrefix + dom_id};
    std::vector<std::string> args{kFuncPrefix, dom_id, doc.dump()};
    args.insert(args.end(), func_ids.begin(), func_ids.end());
    return redis_->eval<long long>(
               kReplaceDomain, keys.begin(), keys.end(), args.begin(), args.end()) == 1;
}

bool CapifStore::delete_provider_domain(const std::string& dom_id) {
    const std::vector<std::string> keys{kDomPrefix + dom_id, kDomSet, regsec_key(dom_id)};
    const std::vector<std::string> args{kFuncPrefix, dom_id};
    return redis_->eval<long long>(
               kDeleteDomain, keys.begin(), keys.end(), args.begin(), args.end()) == 1;
}

std::optional<std::string> CapifStore::domain_of_function(const std::string& func_id) {
    const auto v = redis_->get(kFuncPrefix + func_id);
    if (!v) {
        return std::nullopt;
    }
    return *v;
}

std::string CapifStore::regsec_key(const std::string& dom_id) {
    return kRegSecPrefix + dom_id;
}

void CapifStore::set_regsec_sealed(const std::string& dom_id, const std::string& sealed_hex) {
    redis_->set(regsec_key(dom_id), sealed_hex);
}

std::optional<std::string> CapifStore::regsec_sealed(const std::string& dom_id) {
    const auto v = redis_->get(regsec_key(dom_id));
    if (!v) {
        return std::nullopt;
    }
    return *v;
}

bool CapifStore::create_invoker(const std::string& invoker_id, const nlohmann::json& doc) {
    const std::vector<std::string> keys{kInvokerSet, kInvokerPrefix + invoker_id};
    const std::vector<std::string> args{std::to_string(max_invokers_), invoker_id, doc.dump()};
    if (redis_->eval<long long>(kCreate, keys.begin(), keys.end(), args.begin(), args.end()) != 1) {
        return false;
    }
    return true;
}

std::optional<nlohmann::json> CapifStore::invoker(const std::string& invoker_id) {
    const auto v = redis_->get(kInvokerPrefix + invoker_id);
    if (!v) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(nlohmann::json::parse(*v, nullptr, false));
}

bool CapifStore::replace_invoker(const std::string& invoker_id, const nlohmann::json& doc) {
    // SET XX: only an existing resource is replaced.
    return redis_->set(kInvokerPrefix + invoker_id,
                       doc.dump(),
                       std::chrono::milliseconds(0),
                       sw::redis::UpdateType::EXIST);
}

bool CapifStore::delete_invoker(const std::string& invoker_id) {
    const bool existed = redis_->del(kInvokerPrefix + invoker_id) == 1;
    redis_->srem(kInvokerSet, invoker_id);
    return existed;
}

bool CapifStore::create_service_api(const std::string& api_id, const nlohmann::json& doc) {
    const std::vector<std::string> keys{kApiSet, kApiPrefix + api_id};
    const std::vector<std::string> args{std::to_string(max_service_apis_), api_id, doc.dump()};
    return redis_->eval<long long>(kCreate, keys.begin(), keys.end(), args.begin(), args.end()) ==
           1;
}

std::optional<nlohmann::json> CapifStore::service_api(const std::string& api_id) {
    const auto v = redis_->get(kApiPrefix + api_id);
    if (!v) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(nlohmann::json::parse(*v, nullptr, false));
}

bool CapifStore::replace_service_api(const std::string& api_id, const nlohmann::json& doc) {
    return redis_->set(kApiPrefix + api_id,
                       doc.dump(),
                       std::chrono::milliseconds(0),
                       sw::redis::UpdateType::EXIST);
}

bool CapifStore::delete_service_api(const std::string& api_id) {
    const bool existed = redis_->del(kApiPrefix + api_id) == 1;
    redis_->srem(kApiSet, api_id);
    return existed;
}

std::vector<nlohmann::json> CapifStore::service_apis() {
    return documents(*redis_, kApiSet, kApiPrefix);
}

std::vector<nlohmann::json> CapifStore::invokers() {
    return documents(*redis_, kInvokerSet, kInvokerPrefix);
}

void CapifStore::set_security_context(const std::string& invoker_id, const nlohmann::json& doc) {
    redis_->set(kSecCtxPrefix + invoker_id, doc.dump());
}

std::optional<nlohmann::json> CapifStore::security_context(const std::string& invoker_id) {
    return document(*redis_, kSecCtxPrefix + invoker_id);
}

bool CapifStore::delete_security_context(const std::string& invoker_id) {
    return redis_->del(kSecCtxPrefix + invoker_id) == 1;
}

void CapifStore::add_revoked(const std::string& invoker_id, const std::set<std::string>& api_ids) {
    if (!api_ids.empty()) {
        redis_->sadd(kRevokedPrefix + invoker_id, api_ids.begin(), api_ids.end());
    }
}

std::set<std::string> CapifStore::revoked(const std::string& invoker_id) {
    std::set<std::string> out;
    redis_->smembers(kRevokedPrefix + invoker_id, std::inserter(out, out.end()));
    return out;
}

bool CapifStore::restore_revoked(const std::string& invoker_id, const std::string& api_id) {
    return redis_->srem(kRevokedPrefix + invoker_id, api_id) > 0;
}

void CapifStore::delete_revoked(const std::string& invoker_id) {
    redis_->del(kRevokedPrefix + invoker_id);
}

std::map<std::string, std::string> CapifStore::shared_at(const std::string& ccf_id) {
    std::map<std::string, std::string> out;
    redis_->hgetall(kSharedPrefix + ccf_id, std::inserter(out, out.end()));
    return out;
}

void CapifStore::set_shared(const std::string& ccf_id,
                            const std::string& api_id,
                            const std::string& doc) {
    redis_->hset(kSharedPrefix + ccf_id, api_id, doc);
}

void CapifStore::forget_shared(const std::string& ccf_id, const std::string& api_id) {
    redis_->hdel(kSharedPrefix + ccf_id, api_id);
}

void CapifStore::set_foreign_invoker(const std::string& invoker_id, const json& doc) {
    redis_->set(kForeignPrefix + invoker_id, doc.dump());
    redis_->sadd(kForeignSet, invoker_id);
}

std::optional<json> CapifStore::foreign_invoker(const std::string& invoker_id) {
    const auto text = redis_->get(kForeignPrefix + invoker_id);
    if (!text) {
        return std::nullopt;
    }
    return json::parse(*text);
}

void CapifStore::delete_foreign_invoker(const std::string& invoker_id) {
    redis_->del(kForeignPrefix + invoker_id);
    redis_->srem(kForeignSet, invoker_id);
}

std::vector<json> CapifStore::foreign_invokers() {
    return documents(*redis_, kForeignSet, kForeignPrefix);
}

void CapifStore::set_consent(const std::string& gpsi,
                             const std::string& invoker_id,
                             const std::string& doc) {
    redis_->hset(kConsentPrefix + gpsi, invoker_id, doc);
}

std::map<std::string, std::string> CapifStore::consents(const std::string& gpsi) {
    std::map<std::string, std::string> out;
    redis_->hgetall(kConsentPrefix + gpsi, std::inserter(out, out.end()));
    return out;
}

bool CapifStore::delete_consent(const std::string& gpsi, const std::string& invoker_id) {
    return redis_->hdel(kConsentPrefix + gpsi, invoker_id) > 0;
}

void CapifStore::set_code(const std::string& code, const json& doc, std::chrono::seconds ttl) {
    redis_->set(kCodePrefix + code, doc.dump(), ttl);
}

std::optional<json> CapifStore::take_code(const std::string& code) {
    const auto text = redis_->command<sw::redis::OptionalString>("GETDEL", kCodePrefix + code);
    if (!text) {
        return std::nullopt;
    }
    return json::parse(*text);
}

void CapifStore::add_owner_token(const std::string& gpsi,
                                 const std::string& invoker_id,
                                 const std::string& token,
                                 std::chrono::seconds ttl) {
    const auto key = kOwnerTokenPrefix + gpsi + ":" + invoker_id;
    redis_->lpush(key, token);
    redis_->ltrim(key, 0, 999);
    redis_->expire(key, ttl);
}

std::vector<std::string> CapifStore::take_owner_tokens(const std::string& gpsi,
                                                       const std::string& invoker_id) {
    const auto key = kOwnerTokenPrefix + gpsi + ":" + invoker_id;
    std::vector<std::string> out;
    redis_->lrange(key, 0, -1, std::back_inserter(out));
    redis_->del(key);
    return out;
}

bool CapifStore::create_event_subscription(const std::string& id,
                                           const nlohmann::json& doc,
                                           std::size_t limit) {
    const std::vector<std::string> keys{kEventSet, kEventPrefix + id};
    const std::vector<std::string> args{std::to_string(limit), id, doc.dump()};
    return redis_->eval<long long>(kCreate, keys.begin(), keys.end(), args.begin(), args.end()) ==
           1;
}

std::optional<nlohmann::json> CapifStore::event_subscription(const std::string& id) {
    return document(*redis_, kEventPrefix + id);
}

bool CapifStore::replace_event_subscription(const std::string& id, const nlohmann::json& doc) {
    return redis_->set(kEventPrefix + id,
                       doc.dump(),
                       std::chrono::milliseconds(0),
                       sw::redis::UpdateType::EXIST);
}

bool CapifStore::delete_event_subscription(const std::string& id) {
    const bool existed = redis_->del(kEventPrefix + id) == 1;
    redis_->del(kEventReportsPrefix + id);
    redis_->srem(kEventSet, id);
    return existed;
}

std::vector<nlohmann::json> CapifStore::event_subscriptions() {
    std::vector<std::string> ids;
    redis_->smembers(kEventSet, std::back_inserter(ids));
    std::vector<nlohmann::json> out;
    for (const auto& id : ids) {
        if (auto doc = event_subscription(id)) {
            (*doc)["id"] = id;
            out.push_back(std::move(*doc));
        }
    }
    return out;
}

long long CapifStore::count_event_report(const std::string& id) {
    return redis_->incr(kEventReportsPrefix + id);
}

void CapifStore::add_log(const nlohmann::json& doc, std::size_t limit) {
    redis_->lpush(kLogs, doc.dump());
    redis_->ltrim(kLogs, 0, static_cast<long long>(limit) - 1);
}

std::vector<nlohmann::json> CapifStore::logs(long long from, long long count) {
    std::vector<std::string> raw;
    redis_->lrange(kLogs, from, from + count - 1, std::back_inserter(raw));
    std::vector<nlohmann::json> out;
    out.reserve(raw.size());
    for (const auto& r : raw) {
        // An entry that does not parse keeps its place, so that a page never looks like the end.
        out.push_back(nlohmann::json::parse(r, nullptr, false));
    }
    return out;
}

void CapifStore::set_told_policy(const std::string& api_id, const std::string& policy) {
    redis_->set(kPolicyPrefix + api_id, policy);
}

std::optional<std::string> CapifStore::told_policy(const std::string& api_id) {
    const auto v = redis_->get(kPolicyPrefix + api_id);
    if (!v) {
        return std::nullopt;
    }
    return *v;
}

void CapifStore::delete_told_policy(const std::string& api_id) {
    redis_->del(kPolicyPrefix + api_id);
}

} // namespace capif
