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
const std::string kEvSubPrefix = "capif:evsub:";
const std::string kEvSubReportsPrefix = "capif:evsub-reports:";
const std::string kEvSubSet = "capif:evsubs";
const std::string kSecCtxPrefix = "capif:secctx:";
const std::string kSecCtxSet = "capif:secctxs";

// KEYS[1] the ID set, KEYS[2] the document key. ARGV[1] the limit, ARGV[2] the ID, ARGV[3] the
// document. The count and the writes run as one script, so concurrent creates cannot both pass a
// limit that leaves room for one.
const std::string kCreate = R"lua(
if redis.call('SCARD', KEYS[1]) >= tonumber(ARGV[1]) then return 0 end
redis.call('SADD', KEYS[1], ARGV[2])
redis.call('SET', KEYS[2], ARGV[3])
return 1
)lua";

// As kCreate, but 2 (nothing written) when the document key already exists.
const std::string kCreateOnce = R"lua(
if redis.call('EXISTS', KEYS[2]) == 1 then return 2 end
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
    return all_docs(kApiSet, kApiPrefix);
}

std::vector<nlohmann::json> CapifStore::all_docs(const std::string& set,
                                                 const std::string& prefix) {
    std::vector<std::string> ids;
    redis_->smembers(set, std::back_inserter(ids));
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
    redis_->mget(keys.begin(), keys.end(), std::back_inserter(values));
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

std::optional<nlohmann::json> CapifStore::doc(const std::string& key) {
    const auto v = redis_->get(key);
    if (!v) {
        return std::nullopt;
    }
    return std::optional<nlohmann::json>(nlohmann::json::parse(*v, nullptr, false));
}

bool CapifStore::create_event_subscription(const std::string& sub_id, const nlohmann::json& doc) {
    const std::vector<std::string> keys{kEvSubSet, kEvSubPrefix + sub_id};
    const std::vector<std::string> args{
        std::to_string(max_event_subscriptions_), sub_id, doc.dump()};
    return redis_->eval<long long>(kCreate, keys.begin(), keys.end(), args.begin(), args.end()) ==
           1;
}

std::optional<nlohmann::json> CapifStore::event_subscription(const std::string& sub_id) {
    return doc(kEvSubPrefix + sub_id);
}

bool CapifStore::replace_event_subscription(const std::string& sub_id, const nlohmann::json& doc) {
    return redis_->set(kEvSubPrefix + sub_id,
                       doc.dump(),
                       std::chrono::milliseconds(0),
                       sw::redis::UpdateType::EXIST);
}

bool CapifStore::delete_event_subscription(const std::string& sub_id) {
    const bool existed = redis_->del(kEvSubPrefix + sub_id) == 1;
    redis_->del(kEvSubReportsPrefix + sub_id);
    redis_->srem(kEvSubSet, sub_id);
    return existed;
}

std::vector<nlohmann::json> CapifStore::event_subscriptions() {
    return all_docs(kEvSubSet, kEvSubPrefix);
}

long long CapifStore::count_report(const std::string& sub_id) {
    return redis_->incr(kEvSubReportsPrefix + sub_id);
}

CapifStore::CreateResult CapifStore::create_security_context(const std::string& invoker_id,
                                                             const nlohmann::json& doc) {
    const std::vector<std::string> keys{kSecCtxSet, kSecCtxPrefix + invoker_id};
    const std::vector<std::string> args{std::to_string(max_invokers_), invoker_id, doc.dump()};
    switch (
        redis_->eval<long long>(kCreateOnce, keys.begin(), keys.end(), args.begin(), args.end())) {
        case 1:
            return CreateResult::Created;
        case 2:
            return CreateResult::Exists;
        default:
            return CreateResult::Full;
    }
}

std::optional<nlohmann::json> CapifStore::security_context(const std::string& invoker_id) {
    return doc(kSecCtxPrefix + invoker_id);
}

bool CapifStore::replace_security_context(const std::string& invoker_id,
                                          const nlohmann::json& doc) {
    return redis_->set(kSecCtxPrefix + invoker_id,
                       doc.dump(),
                       std::chrono::milliseconds(0),
                       sw::redis::UpdateType::EXIST);
}

bool CapifStore::delete_security_context(const std::string& invoker_id) {
    const bool existed = redis_->del(kSecCtxPrefix + invoker_id) == 1;
    redis_->srem(kSecCtxSet, invoker_id);
    return existed;
}

} // namespace capif
