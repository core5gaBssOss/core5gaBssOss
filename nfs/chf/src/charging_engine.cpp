#include "charging_engine.hpp"

#include "sbi_core/datetime.hpp"
#include "sbi_core/uuid.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <nf_config/nf_config.hpp>
#include <vector>

#include "balance_request.hpp"
#include "charging_information.hpp"
#include "unit_pooling.hpp"

namespace chf {

namespace {
SpendingObserver& spending_observer() {
    static SpendingObserver observer;
    return observer;
}

RefusalObserver& refusal_observer() {
    static RefusalObserver observer;
    return observer;
}

void report_spending(const std::string& supi, double amount) {
    if (spending_observer()) {
        spending_observer()(supi, amount);
    }
}

SettlementOutbox*& settlement_outbox() {
    static SettlementOutbox* outbox = nullptr;
    return outbox;
}
} // namespace

void set_refusal_observer(RefusalObserver observer) {
    refusal_observer() = std::move(observer);
}

void set_spending_observer(SpendingObserver observer) {
    spending_observer() = std::move(observer);
}

namespace {
CustomerProducts*& customer_products() {
    static CustomerProducts* products = nullptr;
    return products;
}
} // namespace

void set_customer_products(CustomerProducts* products) {
    customer_products() = products;
}

namespace {

using nlohmann::json;

} // namespace

// Task #109 (ADR-0274): these two returned in-source literals
// (https://127.0.0.1:7785/7786) when their env var was unset. The env override stays -- it is how
// the existing integration tests point CHF at their own instances -- but the fallback is now
// config/chf.json, because the standing rule is that a deployment endpoint never lives in a .cpp
// literal. nf_config::require applies the env override itself, so the two paths collapse into one.
//
// Read once via a function-local static rather than per call: these sit on CHF's charging hot
// path (six call sites across offering lookup, reserve and adjust), and re-reading a JSON file per
// HTTP request would be a real cost for a value that cannot change while the process runs.
// main() touches both at startup (see its own comment) so a missing key fails fast at boot
// instead of surfacing mid-request.
namespace {

std::string load_peer_base(const char* key, const char* env_name) {
    const auto config = nf_config::load("chf", CONFIG_DIR);
    return nf_config::require<std::string>(config, key, env_name);
}

} // namespace

// Autoscaling support (project_autoscaling_mandate): a peer base URL may be a comma-separated LIST
// of instance URLs. CHF round-robins across them per call, so scaling the callee tier out (N
// product-catalog / balance-management instances) gives N-way rating concurrency without CHF
// having to change -- the caller-side load balancing horizontal scaling needs. A single URL (no
// comma) behaves exactly as before.
std::vector<std::string> parse_peer_bases(const std::string& value) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= value.size()) {
        const auto comma = value.find(',', start);
        const auto end = (comma == std::string::npos) ? value.size() : comma;
        auto url = value.substr(start, end - start);
        // trim surrounding whitespace
        const auto b = url.find_first_not_of(" \t");
        const auto e = url.find_last_not_of(" \t");
        if (b != std::string::npos) {
            out.push_back(url.substr(b, e - b + 1));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return out;
}

const std::string& round_robin(const std::vector<std::string>& bases) {
    static std::atomic<std::size_t> counter{0};
    return bases[counter.fetch_add(1, std::memory_order_relaxed) % bases.size()];
}

std::string product_catalog_base() {
    static const std::vector<std::string> bases =
        parse_peer_bases(load_peer_base("product_catalog_base_url", "CHF_PRODUCT_CATALOG_BASE"));
    return round_robin(bases);
}

std::string balance_management_base() {
    static const std::vector<std::string> bases = parse_peer_bases(
        load_peer_base("balance_management_base_url", "CHF_BALANCE_MANAGEMENT_BASE"));
    return round_robin(bases);
}

std::uint64_t max_volume_grant() {
    static const std::uint64_t octets = [] {
        const auto megabytes = nf_config::optional<std::int64_t>(nf_config::load("chf", CONFIG_DIR),
                                                                 "max_volume_grant_megabytes",
                                                                 "CHF_MAX_VOLUME_GRANT_MEGABYTES")
                                   .value_or(512);
        if (megabytes < 0 || megabytes > 1'000'000) {
            nf_config::fatal("chf: max_volume_grant_megabytes must be 0 (no limit) to 1000000");
        }
        return static_cast<std::uint64_t>(megabytes) * 1'000'000U;
    }();
    return octets;
}

// ADR-0072 (gap-closure: real N40 product-configurability). Real TMF620 extension-point lookup:
// `prodSpecCharValueUse`/`productSpecCharacteristicValue` is the spec's own generic mechanism for
// vendor/domain-specific configurable attributes (this file's own header already establishes this
// project's use of it for S-NSSAI/5QI/SLA-tier-class characteristics) -- 3GPP charging concepts
// like `ratingGroup` and TS 32.291's own quota-policy fields have no NATIVE TMF620 field of their
// own (TMF620 doesn't know what a 3GPP rating group is), so this is the real, correct extension
// point for them, not a fabricated shortcut. Looked up by the characteristic's real `name` field
// (no existing precedent in this codebase for id-vs-name lookup convention before this function,
// `name` chosen as the human-readable, GUI-facing key a real operator/GUI would set).
std::optional<nlohmann::json> find_characteristic_value(
    const std::vector<bss_sid::ProductSpecificationCharacteristicValueUse>& characteristics,
    const std::string& name) {
    for (const auto& c : characteristics) {
        if (c.name.value_or("") != name || c.productSpecCharacteristicValue.empty()) {
            continue;
        }
        return c.productSpecCharacteristicValue.front().value;
    }
    return std::nullopt;
}

// `times` the time and the money of a rating that has one unit of its price.
static void scale_time_grant(RatingResult& rating, int times) {
    const auto unit = static_cast<std::uint32_t>(rating.unitSize);
    rating.grant->time = unit * static_cast<std::uint32_t>(times);
    if (rating.cost.has_value() && rating.cost->value.has_value()) {
        rating.cost->value = rating.unitPrice * times;
    }
}

nlohmann::json
collect_charging_attributes(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                            const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage) {
    nlohmann::json attributes = nlohmann::json::object();
    attributes["ratingGroup"] = usage.ratingGroup;
    if (usage.uPFID.has_value()) {
        attributes["uPFID"] = *usage.uPFID;
    }
    if (request.subscriberIdentifier.has_value()) {
        attributes["subscriberIdentifier"] = *request.subscriberIdentifier;
    }
    if (request.tenantIdentifier.has_value()) {
        attributes["tenantIdentifier"] = *request.tenantIdentifier;
    }
    // ADR-0344: the SERVICE this request charges for, as a scopable attribute. Without it an
    // operator cannot price an SMS differently from a PDU session, because nothing in the request
    // told the rating engine which one it was looking at.
    if (const auto detected = detect_charging_information(request); detected.present()) {
        attributes["chargingInformationType"] = detected.type;
        // ADR-0344: carried to the CDR writer through the attribute map rather than a new
        // parameter on every call site. Reserved key (leading underscore) so it cannot collide
        // with a flattened field name and cannot be scoped on by accident.
        attributes["_chargingInformationPayload"] = detected.payload;
        // ADR-0345: every scalar in every block present, as "<Type>.<dotted.path>". This is what
        // lets an operator price on any field the specification defines -- an SMS message type, an
        // MMTel supplementary service, an MBS session id -- without an engineering change here.
        // Added ALONGSIDE the hand-picked attributes above, never replacing them: those are the
        // short, stable names existing catalog entries already scope on, and renaming them would
        // silently break every configured product.
        flatten_attributes(detected.payload, std::string{}, attributes);
    }
    if (request.pDUSessionChargingInformation.has_value() &&
        request.pDUSessionChargingInformation->userInformation.has_value() &&
        request.pDUSessionChargingInformation->userInformation->servedGPSI.has_value()) {
        attributes["servedGPSI"] =
            *request.pDUSessionChargingInformation->userInformation->servedGPSI;
    }
    if (request.pDUSessionChargingInformation.has_value() &&
        request.pDUSessionChargingInformation->pduSessionInformation.has_value()) {
        const auto& pdu = *request.pDUSessionChargingInformation->pduSessionInformation;
        attributes["dnnId"] = pdu.dnnId;
        attributes["pduSessionID"] = pdu.pduSessionID;
        if (pdu.networkSlicingInfo.has_value()) {
            // The S-NSSAI as the spec shapes it ({sst, sd}), so a catalog scope can constrain the
            // whole thing or -- via an array of them -- a set of slices.
            attributes["sNSSAI"] = nlohmann::json(pdu.networkSlicingInfo->sNSSAI);
        }
        if (pdu.ratType.has_value()) {
            attributes["ratType"] = nlohmann::json(*pdu.ratType);
        }
        if (pdu.chargingCharacteristics.has_value()) {
            attributes["chargingCharacteristics"] = *pdu.chargingCharacteristics;
        }
        // hPlmnId vs servingCNPlmnId is what makes a session roaming or not, so both are exposed:
        // C5's roaming rating is a scope over these two rather than a separate feature.
        if (pdu.hPlmnId.has_value()) {
            attributes["hPlmnId"] = nlohmann::json(*pdu.hPlmnId);
        }
        if (pdu.servingCNPlmnId.has_value()) {
            attributes["servingCNPlmnId"] = nlohmann::json(*pdu.servingCNPlmnId);
        }
        // ADR-0305 (C5 of ADR-0300): `roaming`, the one DERIVED attribute here -- every other key
        // is a field copied straight off the request.
        //
        // Why derive it rather than leave operators to scope on `servingCNPlmnId`: a roaming
        // tariff applies to EVERY visited network, so expressing it by exact PLMN would mean one
        // offering per partner and a catalog edit for every new roaming agreement. `roaming` makes
        // "charge roaming traffic differently" a single offering.
        //
        // It is derived, not invented: `servingCNPlmnId != hPlmnId` is the definition of roaming,
        // and both operands are real fields of the request this code already reads. When either is
        // absent the attribute is OMITTED rather than defaulted to false -- a request that does
        // not say where it is served cannot be asserted to be non-roaming, and a scope
        // constraining `roaming` then correctly fails to match rather than silently rating home
        // traffic as roaming or the reverse.
        if (pdu.hPlmnId.has_value() && pdu.servingCNPlmnId.has_value()) {
            attributes["roaming"] =
                nlohmann::json(*pdu.servingCNPlmnId) != nlohmann::json(*pdu.hPlmnId);
        }
    }
    return attributes;
}

namespace {

// One (offering, price) pair's outcome against a single rating request -- extracted so the EXACT
// same business rule (isSellable/Active/ratingGroup/chargingScope/unitOfMeasure, then grant
// building) applies whether the pair came from a live per-candidate HTTP fetch or from
// CatalogSnapshot's cached copy (ADR-0446). `matched` false means "keep scanning the next
// candidate" (the old code's `continue`); `matched` true with an empty `result` means "stop
// scanning, grant nothing" (the old code's early `return {}` for a ratingGroup/scope match with no
// usable `unitOfMeasure` -- a real, pre-existing short-circuit, preserved exactly, not relaxed into
// "try the next candidate instead").
struct MatchAttempt {
    bool matched = false;
    std::optional<RatingResult> result;
};

// The one quantity a grant has: octets, seconds or service units.
double granted_units(const sbi_gen::GrantedUnit& grant) {
    if (grant.totalVolume.has_value()) {
        return static_cast<double>(*grant.totalVolume);
    }
    if (grant.time.has_value()) {
        return static_cast<double>(*grant.time);
    }
    return static_cast<double>(grant.serviceSpecificUnits.value_or(0));
}

MatchAttempt try_rate_against(const bss_sid::ProductOffering& offering,
                              const bss_sid::ProductOfferingPrice& price,
                              std::int64_t rating_group,
                              const std::string& supi,
                              AiQuotaSizer* ai_quota_sizer,
                              QuotaFeatureStore* quota_feature_store,
                              const nlohmann::json& attributes,
                              bool owned) {
    // ADR-0850: isSellable is about new sales. A customer keeps the product they bought.
    if ((!owned && !offering.isSellable.value_or(false)) ||
        offering.lifecycleStatus.value_or("") != "Active") {
        return {false, std::nullopt};
    }

    // ADR-0309: a single integer, or an ARRAY meaning any-of -- which is what lets ONE
    // offering price cover voice and data rating groups as a single combined bundle.
    const auto rg_value = find_characteristic_value(price.prodSpecCharValueUse, "ratingGroup");
    if (!rg_value.has_value() || !rating_group_matches(*rg_value, rating_group)) {
        return {false, std::nullopt};
    }

    // ADR-0303: the offering's own attribute scope, from the catalog. An offering priced for
    // one slice, one UPF or one visited PLMN is skipped for a request that does not match it,
    // so the NEXT matching offering is used instead -- which is what makes "10 GB on slice 1
    // OR 5 GB on slice 10" two real, separately-priced products rather than one.
    const auto scope = find_characteristic_value(price.prodSpecCharValueUse, "chargingScope");
    if (scope.has_value() && !charging_scope_matches(*scope, attributes)) {
        spdlog::debug("chf: ProductOfferingPrice {} matches ratingGroup {} but its "
                      "chargingScope does not match this request's attributes",
                      price.id.value_or(""),
                      rating_group);
        return {false, std::nullopt};
    }

    if (!price.unitOfMeasure.has_value() || !price.unitOfMeasure->amount.has_value()) {
        spdlog::info("chf: ProductOfferingPrice {} matches ratingGroup {} but has no "
                     "unitOfMeasure, granting nothing",
                     *price.id,
                     rating_group);
        return {true, std::nullopt};
    }

    RatingResult result;
    // ADR-0330: the operator's own exchange rate between units, if this price declares one.
    // Parsed here, next to chargingScope, because it is the same kind of thing: a commercial
    // term 3GPP leaves to the operator, carried as catalog data rather than decided in code.
    const auto pooling =
        parse_unit_pooling(find_characteristic_value(price.prodSpecCharValueUse, "unitPooling"));
    result.poolOctetsPerSecond = pooling.octets_per_second.value_or(0.0);
    result.poolOctetsPerServiceUnit = pooling.octets_per_service_unit.value_or(0.0);
    sbi_gen::GrantedUnit grant{};
    const auto amount = *price.unitOfMeasure->amount;
    const auto units = price.unitOfMeasure->units.value_or("");
    // ADR-0304 (C2 of ADR-0300): DURATION units produce a real `GrantedUnit.time`.
    //
    // Until now every non-GB/MB unit fell into `serviceSpecificUnits`, so a per-minute voice
    // price silently became a service-unit grant and `GrantedUnit.time` was NEVER populated
    // anywhere in this project. Three separately-disclosed gaps all traced back to that one
    // fact: CAP's `maxCallPeriodDuration` is derived from `grant->time` and was therefore
    // always 0 (ADR-0298), CAP's finalization could not be proportional because its report is
    // in time while its grant was in volume (ADR-0297), and time-based bundles were listed as
    // Partial in README's product table. This closes all three at the source.
    //
    // Units are matched case-insensitively against the real TM Forum `unitOfMeasure.units`
    // string an operator configures. `GrantedUnit.time` is Uint32 SECONDS per TS 32.291, so
    // every duration unit converts to seconds here rather than being carried in its own scale.
    std::string unit_upper;
    unit_upper.reserve(units.size());
    for (const char c : units) {
        unit_upper.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
    if (unit_upper == "GB") {
        grant.totalVolume = static_cast<std::uint64_t>(amount * 1'000'000'000.0);
    } else if (unit_upper == "MB") {
        grant.totalVolume = static_cast<std::uint64_t>(amount * 1'000'000.0);
    } else if (unit_upper == "SEC" || unit_upper == "SECOND" || unit_upper == "SECONDS" ||
               unit_upper == "S") {
        grant.time = static_cast<std::uint32_t>(amount);
    } else if (unit_upper == "MIN" || unit_upper == "MINUTE" || unit_upper == "MINUTES") {
        grant.time = static_cast<std::uint32_t>(amount * 60.0);
    } else if (unit_upper == "HOUR" || unit_upper == "HOURS" || unit_upper == "HR" ||
               unit_upper == "H") {
        grant.time = static_cast<std::uint32_t>(amount * 3600.0);
    } else if (unit_upper == "DAY" || unit_upper == "DAYS") {
        grant.time = static_cast<std::uint32_t>(amount * 86400.0);
    } else {
        grant.serviceSpecificUnits = static_cast<std::uint64_t>(amount);
    }
    result.grant = grant;
    result.cost = price.price;
    result.tariffId = price.id;
    result.tariffVersion = price.version;
    result.offeringId = offering.id;
    result.offeringName = offering.name;
    result.priceName = price.name;
    result.unitPrice = price.price.has_value() ? price.price->value.value_or(0.0) : 0.0;
    result.unitSize = granted_units(grant);

    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "validityTime");
        v.has_value() && v->is_number_integer()) {
        result.validityTimeSec = v->get<std::int64_t>();
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "quotaHoldingTime");
        v.has_value() && v->is_number_integer()) {
        result.quotaHoldingTimeSec = v->get<std::int64_t>();
    }
    if (const auto v =
            find_characteristic_value(price.prodSpecCharValueUse, "volumeQuotaThreshold");
        v.has_value() && v->is_number_integer()) {
        result.volumeQuotaThreshold = v->get<std::int64_t>();
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "timeQuotaThreshold");
        v.has_value() && v->is_number_integer()) {
        result.timeQuotaThreshold = v->get<std::int64_t>();
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "unitQuotaThreshold");
        v.has_value() && v->is_number_integer()) {
        result.unitQuotaThreshold = v->get<std::int64_t>();
    }

    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "freeBelowSeconds");
        v.has_value() && v->is_number() && *v > 0.0) {
        result.free_below = v->get<double>();
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "included");
        v.has_value()) { // ADR-1006
        using Kind = bss_sid::IncludedAmount::Kind;
        result.included = bss_sid::parse_included_amount(*v);
        const auto kind = grant.totalVolume.has_value() ? Kind::kOctets
                          : grant.time.has_value()      ? Kind::kSeconds
                                                        : Kind::kUnits;
        if (!result.included.has_value() || result.included->kind != kind ||
            result.poolOctetsPerSecond > 0.0 || result.poolOctetsPerServiceUnit > 0.0) {
            spdlog::warn("chf: included of ProductOfferingPrice {} is not understood, or not of "
                         "the unit of its price, granting nothing",
                         price.id.value_or(""));
            return {true, std::nullopt};
        }
    }
    result.cheapest =
        find_characteristic_value(price.prodSpecCharValueUse, "cheapest") == json(true);
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "refuseIf");
        v.has_value()) { // ADR-1003
        auto condition = *v;
        std::string message;
        if (condition.is_object() && condition.contains("message") && // ADR-1011
            condition.at("message").is_string()) {
            message = condition.at("message").get<std::string>();
            condition.erase("message");
        }
        result.refuse = parse_condition(ChargingCondition::When::kIf, condition);
        if (result.refuse.has_value()) {
            result.refuse->message = std::move(message);
        }
        if (!result.refuse.has_value()) {
            spdlog::warn("chf: refuseIf of ProductOfferingPrice {} is not understood, granting "
                         "nothing",
                         price.id.value_or(""));
            return {true, std::nullopt};
        }
    }
    for (const auto& [name, when] : {std::pair{"chargedWhile", ChargingCondition::When::kWhile},
                                     std::pair{"chargedIf", ChargingCondition::When::kIf}}) {
        const auto v = find_characteristic_value(price.prodSpecCharValueUse, name); // ADR-1003
        if (!v.has_value()) {
            continue;
        }
        const auto condition = parse_condition(when, *v);
        if (!condition.has_value() || result.condition.has_value()) {
            spdlog::warn("chf: {} of ProductOfferingPrice {} is not understood, granting nothing",
                         name,
                         price.id.value_or(""));
            return {true, std::nullopt};
        }
        result.condition = condition;
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "personSharePercent");
        v.has_value()) { // ADR-1001
        if (v->is_number() && *v >= 0.0 && *v <= 100.0) {
            result.share = v->get<double>() / 100.0;
        } else {
            spdlog::warn("chf: personSharePercent of ProductOfferingPrice {} is no number from 0 "
                         "to 100, nobody gets a share",
                         price.id.value_or(""));
        }
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "share");
        v.has_value()) { // ADR-1001: to a balance that the price names
        const auto part = v->is_object() ? v->value("percent", json()) : json();
        const auto to = v->is_object() ? v->value("to", json()) : json();
        if (part.is_number() && part >= 0.0 && part <= 100.0 && to.is_string() &&
            is_safe_supi(to.get<std::string>()) && result.share == 0.0) {
            result.share = part.get<double>() / 100.0;
            result.share_to = to.get<std::string>();
        } else {
            spdlog::warn("chf: share of ProductOfferingPrice {} is not understood, nobody gets one",
                         price.id.value_or(""));
        }
    }
    if (const auto v = find_characteristic_value(price.prodSpecCharValueUse, "unitsPerGrant");
        v.has_value() && grant.time.has_value()) { // ADR-0989
        if (v->is_number_integer() && *v >= 1 && *v <= 1000) {
            result.unitsPerGrant = v->get<int>();
            scale_time_grant(result, result.unitsPerGrant);
        } else {
            spdlog::warn("chf: unitsPerGrant of ProductOfferingPrice {} is no number from 1 to "
                         "1000, one unit is granted at a time",
                         price.id.value_or(""));
        }
    }

    // ADR-0970: before the quota sizing, whose bounds are then those of the limited grant, and
    // after it, because it may enlarge one. Not with unitPooling: a call that is paid from a volume
    // allowance reports seconds, and its client would not come back at a number of octets.
    const bool pooled = result.poolOctetsPerSecond > 0.0 || result.poolOctetsPerServiceUnit > 0.0;
    const auto limit_volume = [&] {
        if (!grant.totalVolume.has_value() || pooled) {
            return;
        }
        const bool priced = result.cost.has_value() && result.cost->value.has_value();
        const auto limited = limited_grant(
            *grant.totalVolume, priced ? *result.cost->value : 0.0, max_volume_grant());
        grant.totalVolume = limited.volume;
        result.grant = grant;
        if (priced) {
            result.cost->value = limited.cost;
        }
    };
    limit_volume();

    // P4.8 (CHARGING_PROMPT.md Angle 1a, ADR-0074): predictive quota sizing. Real, disclosed
    // scope: only totalVolume (GB/MB) grants are AI-adjustable -- serviceSpecificUnits has no
    // meaningful "predicted usage" quantity to compare against in this project's own schema.
    // "This model informs the decision. The deterministic rating engine makes it." -- the
    // model below only ever SUGGESTS a usage figure; the actual grant is always the
    // price-configured base multiplied by a clamp to [0.5x, 2.0x], never the raw prediction.
    if (grant.totalVolume.has_value() && *grant.totalVolume > 0 && !supi.empty() &&
        ai_quota_sizer != nullptr && ai_quota_sizer->is_enabled() &&
        quota_feature_store != nullptr) {
        if (const auto snapshot = quota_feature_store->get(supi, rating_group);
            snapshot.has_value() && !snapshot->recentUsedVolumes.empty()) {
            QuotaSizingFeatures features{};
            double sum = 0.0;
            for (const auto v : snapshot->recentUsedVolumes) {
                sum += v;
            }
            features[0] = sum / static_cast<double>(snapshot->recentUsedVolumes.size());
            features[1] = snapshot->recentUsedVolumes.size() >= 2
                              ? snapshot->recentUsedVolumes[0] - snapshot->recentUsedVolumes[1]
                              : 0.0;
            const auto now_unix =
                static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count());
            features[2] = snapshot->lastInvocationUnixSec.has_value()
                              ? static_cast<double>(now_unix - *snapshot->lastInvocationUnixSec)
                              : 0.0;
            features[3] = snapshot->lastGrantedTotalVolume.value_or(0.0);

            if (const auto predicted = ai_quota_sizer->predict(features); predicted.has_value()) {
                const double base = static_cast<double>(*grant.totalVolume);
                const double raw_multiplier = *predicted / base;
                // ADR-0528: the reservation follows the grant, so the price per octet is the
                // catalog's whatever the model predicts (guardrail 7).
                const auto scaled = ai_scaled_grant(
                    *grant.totalVolume,
                    result.cost.has_value() ? result.cost->value.value_or(0.0) : 0.0,
                    *predicted,
                    ai_quota_sizer->min_multiplier(),
                    ai_quota_sizer->max_multiplier());
                grant.totalVolume = scaled.volume;
                result.grant = grant;
                if (result.cost.has_value() && result.cost->value.has_value()) {
                    result.cost->value = scaled.cost;
                }
                limit_volume();
                const double multiplier = static_cast<double>(*grant.totalVolume) / base;
                result.aiAdvisory = json{
                    {"model_version", ai_quota_sizer->model_version()},
                    {"features",
                     json{{kQuotaSizingFeatureNames[0], features[0]},
                          {kQuotaSizingFeatureNames[1], features[1]},
                          {kQuotaSizingFeatureNames[2], features[2]},
                          {kQuotaSizingFeatureNames[3], features[3]}}},
                    {"predicted_usage_octets", *predicted},
                    {"base_grant_octets", base},
                    {"raw_multiplier", raw_multiplier},
                    {"applied_multiplier", multiplier},
                    {"clamped_low", raw_multiplier < 0.5},
                    {"clamped_high", raw_multiplier > 2.0},
                    {"deterministic_bound", "[0.5x, 2.0x] of price-configured grant"},
                };
                spdlog::info("chf: AI quota sizing adjusted grant for SUPI={} ratingGroup={} "
                             "by {:.3f}x (raw {:.3f}x, base {} octets -> {} octets)",
                             supi,
                             rating_group,
                             multiplier,
                             raw_multiplier,
                             static_cast<std::uint64_t>(base),
                             *grant.totalVolume);
            }
        }
    }

    spdlog::info("chf: rating engine granted {} from ProductOffering '{}' / ProductOfferingPrice "
                 "'{}' (ratingGroup={})",
                 // ADR-0839: by the field the grant has. A time grant (SEC/MIN/HOUR/DAY) has
                 // neither totalVolume nor serviceSpecificUnits, and reading one aborted the CHF.
                 grant.totalVolume.has_value() ? std::to_string(*grant.totalVolume) + " octets"
                 : grant.time.has_value()      ? std::to_string(*grant.time) + " s"
                                          : std::to_string(grant.serviceSpecificUnits.value_or(0)) +
                                                " service-specific units",
                 offering.name.value_or(""),
                 price.name.value_or(""),
                 rating_group);
    return {true, result};
}

// ADR-0850: the pairs to try, in order. With no customer it is the whole catalogue in its own
// order; otherwise the customer's offerings only, in the customer's order.
template <typename Item, typename IdOf>
std::vector<Item>
in_customer_order(std::vector<Item> items, const CustomerProfile* customer, const IdOf& id_of) {
    if (customer == nullptr) {
        return items;
    }
    std::vector<Item> out;
    for (const auto& id : customer->offering_ids) {
        for (const auto& item : items) {
            if (id_of(item) == id) {
                out.push_back(item);
            }
        }
    }
    return out;
}

} // namespace

RatingResult build_rating_grant(sbi_core::http2::Client& catalog_client,
                                std::int64_t rating_group,
                                const std::string& supi,
                                AiQuotaSizer* ai_quota_sizer,
                                QuotaFeatureStore* quota_feature_store,
                                const nlohmann::json& attributes,
                                CatalogSnapshot* catalog_snapshot,
                                const CustomerProfile* customer) {
    // ADR-0446: the snapshot path. Real match semantics identical to the live-fetch path below --
    // same try_rate_against, same "first candidate in collection order that matches" rule -- the
    // only difference is the (offering, price) pairs come from an in-memory copy instead of one SBI
    // call per offering.
    if (catalog_snapshot != nullptr && catalog_snapshot->ready()) {
        const auto candidates =
            in_customer_order(catalog_snapshot->candidates(),
                              customer,
                              [](const CatalogCandidate& c) { return c.offering.id.value_or(""); });
        std::optional<RatingResult> best;
        const auto per_unit = [](const RatingResult& r) {
            return r.unitSize > 0.0 ? r.unitPrice / r.unitSize : 0.0;
        };
        std::string offering; // of the last price that matched
        for (const auto& candidate : candidates) {
            if (best.has_value() && candidate.offering.id.value_or("") == offering) {
                continue; // one price of each product: its first that fits
            }
            const auto attempt = try_rate_against(candidate.offering,
                                                  candidate.price,
                                                  rating_group,
                                                  supi,
                                                  ai_quota_sizer,
                                                  quota_feature_store,
                                                  attributes,
                                                  customer != nullptr);
            if (!attempt.matched) {
                continue;
            }
            if (!best.has_value() && (!attempt.result.has_value() || !attempt.result->cheapest)) {
                return attempt.result.value_or(RatingResult{});
            }
            offering = candidate.offering.id.value_or("");
            if (attempt.result.has_value() &&
                (!best.has_value() || per_unit(*attempt.result) < per_unit(*best))) {
                best = attempt.result;
            }
        }
        if (best.has_value()) {
            return *best;
        }
        spdlog::info(
            "chf: no Active/isSellable ProductOfferingPrice configures ratingGroup {}, granting "
            "nothing this call",
            rating_group);
        return {};
    }

    // Live-fetch fallback -- byte-identical to this function's own pre-ADR-0446 behaviour (no
    // snapshot passed, e.g. an existing caller or a not-yet-warmed-up snapshot): one
    // GET /productOffering, then one GET /productOfferingPrice/{id} PER CANDIDATE (each price ref
    // of each offering, ADR-0752), stopping at the first match.
    sbi_core::http2::ClientRequest offerings_req;
    offerings_req.method = "GET";
    offerings_req.url = product_catalog_base() + kProductCatalogApiRoot + "/productOffering";
    auto offerings_resp = catalog_client.send(offerings_req);
    if (!offerings_resp.has_value() || offerings_resp->status != 200) {
        spdlog::warn("chf: could not reach bss/product-catalog for rating, granting nothing");
        return {};
    }

    std::vector<bss_sid::ProductOffering> offerings;
    try {
        offerings = json::parse(offerings_resp->body).get<std::vector<bss_sid::ProductOffering>>();
    } catch (const json::exception& e) {
        spdlog::warn("chf: malformed ProductOffering list from product-catalog: {}", e.what());
        return {};
    }

    offerings =
        in_customer_order(std::move(offerings), customer, [](const bss_sid::ProductOffering& o) {
            return o.id.value_or("");
        });
    for (const auto& offering : offerings) {
        // ADR-0752: every price ref of the offering, in its own ref order (same candidate order
        // as CatalogSnapshot), not only the first.
        for (const auto& price_ref : offering.productOfferingPrice) {
            sbi_core::http2::ClientRequest price_req;
            price_req.method = "GET";
            price_req.url = product_catalog_base() + kProductCatalogApiRoot +
                            "/productOfferingPrice/" + price_ref.id;
            auto price_resp = catalog_client.send(price_req);
            if (!price_resp.has_value() || price_resp->status != 200) {
                continue;
            }
            bss_sid::ProductOfferingPrice price;
            try {
                price = json::parse(price_resp->body).get<bss_sid::ProductOfferingPrice>();
            } catch (const json::exception&) {
                continue;
            }

            const auto attempt = try_rate_against(offering,
                                                  price,
                                                  rating_group,
                                                  supi,
                                                  ai_quota_sizer,
                                                  quota_feature_store,
                                                  attributes,
                                                  customer != nullptr);
            if (attempt.matched) {
                return attempt.result.value_or(RatingResult{});
            }
        }
    }

    spdlog::info(
        "chf: no Active/isSellable ProductOfferingPrice configures ratingGroup {}, granting "
        "nothing this call",
        rating_group);
    return {};
}

// nullopt: the balance system did not say.
std::optional<std::string> find_bucket_id(sbi_core::http2::Client& balance_client,
                                          const std::string& supi) {
    sbi_core::http2::ClientRequest req;
    req.method = "GET";
    req.url =
        balance_management_base() + kBalanceManagementApiRoot + "/bucket?relatedParty.id=" + supi;
    auto resp = ask_balance(balance_client, req);
    if (!resp.has_value() || resp->status >= 500) {
        return std::nullopt;
    }
    if (resp->status != 200) {
        return supi;
    }
    try {
        const auto buckets = json::parse(resp->body);
        if (buckets.is_array() && !buckets.empty() && buckets[0].contains("id")) {
            const auto shared_id = buckets[0]["id"].get<std::string>();
            spdlog::info("chf: {} draws from shared bucket {}", supi, shared_id);
            return shared_id;
        }
    } catch (const json::exception& e) {
        spdlog::warn("chf: malformed shared-bucket lookup for {}: {}", supi, e.what());
    }
    return supi;
}

// ADR-0987: who uses the balance, for the limits of an employee and a department on a shared one.
static std::vector<bss_sid::RelatedParty> the_user(const std::string& supi) {
    bss_sid::RelatedParty party{};
    party.id = supi;
    party.role = "user";
    return {party};
}

ReserveOutcome reserve_subscriber_balance(sbi_core::http2::Client& balance_client,
                                          const std::string& supi,
                                          const bss_sid::Money& cost,
                                          const std::string& description,
                                          const std::string& charging_data_ref,
                                          const std::string& key) {
    if (!cost.value.has_value() || *cost.value <= 0.0) {
        // A real, valid TMF620 state (price with no monetary value, or a zero-cost promotional
        // price) -- nothing to reserve, not a failure.
        return ReserveOutcome::Reserved;
    }

    bss_sid::ReserveBalance reserve_req{};
    bss_sid::Quantity amount{};
    amount.amount = *cost.value;
    amount.units = cost.unit;
    reserve_req.amount = amount;
    bss_sid::BucketRef bucket{};
    // ADR-0307: the SHARED bucket when the subscriber belongs to one, else their own.
    const auto bucket_id = find_bucket_id(balance_client, supi);
    if (!bucket_id.has_value()) {
        // Not guessed: the settlement would look for the money in another bucket (ADR-0862).
        spdlog::warn("chf: the balance system does not say which bucket {} draws from", supi);
        return ReserveOutcome::Failed;
    }
    bucket.id = *bucket_id;
    reserve_req.bucket = bucket;
    reserve_req.description = description;
    reserve_req.usageType = "monetary";
    reserve_req.relatedParty = the_user(supi);

    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = balance_management_base() + kBalanceManagementApiRoot + "/reserveBalance";
    req.headers.emplace("content-type", "application/json");
    // ADR-0445/0446 increment 2: NOT a TMF654 field -- see this function's own header comment.
    req.headers.emplace("x-chf-charging-data-ref", charging_data_ref);
    req.headers.emplace("idempotency-key", key + ":reserve");
    req.body = json(reserve_req).dump();

    // ADR-0862, ADR-0958: from here on the money may be held although the session does not count
    // it: without an answer, or if this CHF or Valkey goes away before it is counted. Then the
    // outbox gives it back. Without the note the balance is not asked.
    auto* outbox = settlement_outbox();
    const Settlement undoing{.charging_data_ref = charging_data_ref,
                             .supi = supi,
                             .reserved = *cost.value,
                             .debit = 0.0,
                             .description = description,
                             .key = key,
                             .undo_in_bucket = *bucket_id,
                             .unit = cost.unit.value_or("")};
    if (outbox != nullptr) {
        outbox->undo(undoing, outbox->repeat_window());
    }

    auto resp = ask_balance(balance_client, req);
    if (!resp.has_value() || resp->status != 201) {
        if (outbox != nullptr && resp.has_value() && resp->status < 500) {
            outbox->forget_undo(key); // refused as a request: nothing is held
        } else if (outbox != nullptr) {
            outbox->undo(undoing); // the next try has another key: no reason to wait
        }
        spdlog::warn("chf: reserveBalance call to bss/balance-management failed (SUPI={})", supi);
        return ReserveOutcome::Failed;
    }
    try {
        const auto result = json::parse(resp->body).get<bss_sid::ReserveBalance>();
        if (result.status.value_or("") == "completed") {
            return ReserveOutcome::Reserved;
        }
        if (outbox != nullptr) {
            outbox->forget_undo(key);
        }
        return ReserveOutcome::Refused;
    } catch (const json::exception& e) {
        spdlog::warn("chf: malformed ReserveBalance response: {}", e.what());
        return ReserveOutcome::Failed;
    }
}

namespace {

std::string included_part(std::int64_t rating_group, const std::string& bucket) {
    return fmt::format(":inc:{}:{}", rating_group, bucket);
}

bss_sid::ReserveBalance included_request(const std::string& supi,
                                         const std::string& bucket,
                                         double units,
                                         const std::string& unit,
                                         const std::string& description) {
    bss_sid::ReserveBalance out{};
    bss_sid::Quantity amount{};
    amount.amount = units;
    amount.units = unit;
    out.amount = amount;
    out.bucket.emplace().id = bucket;
    out.description = description;
    out.usageType = "included";
    out.relatedParty = the_user(supi);
    return out;
}

// ADR-1006: takes up to `units`, or with `all` these or none, from the balance of an included
// amount. What it took; std::nullopt without a usable answer. As for money, the outbox gives it
// back when the session does not come to count it.
std::optional<double> take_included(sbi_core::http2::Client& balance_client,
                                    const std::string& supi,
                                    const std::string& bucket,
                                    double units,
                                    const std::string& unit,
                                    bool all,
                                    std::int64_t rating_group,
                                    const std::string& description,
                                    const std::string& charging_data_ref,
                                    const std::string& key) {
    const auto part = included_part(rating_group, bucket);
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = balance_management_base() + kBalanceManagementApiRoot + "/reserveBalance";
    req.headers.emplace("content-type", "application/json");
    req.headers.emplace("x-chf-charging-data-ref", charging_data_ref + part);
    req.headers.emplace("idempotency-key", key + ":reserve");
    if (!all) {
        req.headers.emplace("x-chf-take-up-to", "true");
    }
    req.body = json(included_request(supi, bucket, units, unit, description)).dump();

    Settlement undoing{};
    undoing.charging_data_ref = charging_data_ref;
    undoing.supi = supi;
    undoing.reserved = units;
    undoing.description = description;
    undoing.key = key;
    undoing.undo_in_bucket = bucket;
    undoing.unit = unit;
    undoing.part = part;
    undoing.bucket = bucket;
    undoing.up_to = !all;
    auto* outbox = settlement_outbox();
    if (outbox != nullptr) {
        outbox->undo(undoing, outbox->repeat_window());
    }
    const auto resp = ask_balance(balance_client, req);
    if (resp.has_value() && resp->status == 201) {
        try {
            const auto answer = json::parse(resp->body).get<bss_sid::ReserveBalance>();
            if (answer.status.value_or("") != "completed") {
                if (outbox != nullptr) {
                    outbox->forget_undo(key);
                }
                return 0.0;
            }
            return answer.amount.value().amount.value();
        } catch (const std::exception& e) {
            spdlog::warn("chf: malformed ReserveBalance response: {}", e.what());
            return std::nullopt; // the note stays
        }
    }
    if (outbox != nullptr) {
        if (resp.has_value() && resp->status < 500) {
            outbox->forget_undo(key);
        } else {
            outbox->undo(undoing);
        }
    }
    spdlog::warn("chf: the balance system does not say what is left of {} (SUPI={})", bucket, supi);
    return std::nullopt;
}

void set_units(sbi_gen::GrantedUnit& grant, double units) {
    if (grant.totalVolume.has_value()) {
        grant.totalVolume = static_cast<std::uint64_t>(units);
    } else if (grant.time.has_value()) {
        grant.time = static_cast<std::uint32_t>(units);
    } else {
        grant.serviceSpecificUnits = static_cast<std::uint64_t>(units);
    }
}

// Part of a grant for nothing: its price and what it costs get smaller together (ADR-0867).
void take_part(RatingResult& rating, double part) {
    rating.unitPrice *= part;
    if (rating.cost.has_value() && rating.cost->value.has_value()) {
        *rating.cost->value *= part;
    }
}

} // namespace

void settle_included(sbi_core::http2::Client& balance_client,
                     const SessionGrants& grants,
                     const std::string& supi,
                     const std::string& charging_data_ref,
                     const std::string& description,
                     const std::vector<SettlementInputs>& parts) {
    for (const auto& group : grants.groups) {
        for (const auto& hold : group.holds) {
            // The same amount can be held by two rating groups, such as the minutes of VoNR and
            // VoLTE: each gives back its own.
            double debit = 0.0;
            for (const auto& part : parts) {
                if (!part.rating_group.has_value() || part.rating_group == group.rating_group) {
                    for (const auto& one : included_debits({part})) {
                        debit += one.bucket == hold.bucket ? one.units : 0.0;
                    }
                }
            }
            Settlement settlement{};
            settlement.charging_data_ref = charging_data_ref;
            settlement.supi = supi;
            settlement.reserved = hold.units;
            settlement.debit = std::min(debit, hold.units);
            settlement.description = description;
            settlement.part = included_part(group.rating_group.value_or(0), hold.bucket);
            settlement.bucket = hold.bucket;
            const auto send = [&balance_client](const Settlement& s) {
                return send_settlement(balance_client, s);
            };
            if (auto* outbox = settlement_outbox()) {
                outbox->settle(std::move(settlement), send);
            } else {
                send(settlement);
            }
        }
    }
}

// Real bug found and fixed via live verification, not caught by unit-level reasoning alone:
// bss/balance-management's `ReserveBalance` (positive amount) moves money remainingValue ->
// reservedValue; `AdjustBalance` only ever touches remainingValue directly and its own atomic
// floor check (`remaining_value + amount >= 0`) has no visibility into reservedValue at all.
// Neither operation alone can "commit" a reservation (decrease reservedValue permanently WITHOUT
// crediting remainingValue back first) -- TMF654's own modeled resource set (this project's
// scope, see bss_sid/balance.hpp) has no dedicated "commit" action. The correct way to compose
// the two real primitives into a net "commit" is ORDER-DEPENDENT: unreserve FIRST (ReserveBalance,
// negative amount -- returns the money to remainingValue, always succeeds since exactly this much
// is known to be reserved), THEN debit (AdjustBalance, negative amount -- now succeeds, since the
// money is back in remainingValue) -- net effect: reservedValue permanently decreases by the full
// amount, remainingValue is unchanged (temporarily credited then immediately re-debited the same
// amount). Doing this in the OPPOSITE order (debit before unreserve, this function's first,
// buggy version) makes the debit's own atomic floor check fail (the money is still sitting in
// reservedValue, not yet in remainingValue), so only the unreserve half succeeds -- silently
// refunding the entire reservation instead of committing it. Caught by this ADR's own real
// end-to-end live verification (a real $50 topup, $40 total reserved across Create+Update, then
// Release incorrectly returned the bucket to $50/$0 instead of the correct $10/$0) -- exactly the
// kind of bug this project's "live-verify over self-consistency" discipline exists to catch.
void finalize_subscriber_balance(sbi_core::http2::Client& balance_client,
                                 const std::string& supi,
                                 double total_reserved,
                                 double amount_to_debit,
                                 const std::string& description,
                                 const std::string& charging_data_ref,
                                 bool postpaid,
                                 double counted,
                                 const std::vector<Share>& shares) {
    if (total_reserved <= 0.0) {
        return;
    }
    amount_to_debit = std::clamp(amount_to_debit, 0.0, total_reserved);
    if (postpaid) { // ADR-0850: nothing was held; the Release CDR puts the cost on the bill
        report_spending(supi, amount_to_debit - counted);
        if (shares.empty()) {
            return;
        }
        total_reserved = 0.0; // only the shares are to be settled
        amount_to_debit = 0.0;
    }

    Settlement settlement{.charging_data_ref = charging_data_ref,
                          .supi = supi,
                          .reserved = total_reserved,
                          .debit = amount_to_debit,
                          .description = description,
                          .key = {},
                          .undo_in_bucket = {},
                          .unit = {},
                          .shares = shares,
                          .counted = counted};
    const auto send = [&balance_client](const Settlement& s) {
        return send_settlement(balance_client, s);
    };
    if (auto* outbox = settlement_outbox()) {
        outbox->settle(std::move(settlement), send);
    } else {
        send(settlement);
    }
}

void set_settlement_outbox(SettlementOutbox* outbox) {
    settlement_outbox() = outbox;
}

// ADR-1001: the credit goes to a balance by its name, or to that of a person by the number. True
// when there is nothing left to do.
static bool give_share(sbi_core::http2::Client& balance_client,
                       const Settlement& settlement,
                       const Share& share,
                       const std::string& step) {
    if (share.amount <= 0.0) {
        return true;
    }
    if (!is_safe_supi(share.person)) {
        spdlog::warn("chf: no share for {}: a person is found by the MSISDN only",
                     settlement.charging_data_ref);
        return true;
    }
    std::string bucket_id = share.person;
    if (share.person.starts_with("msisdn-")) {
        bucket_id.clear();
        sbi_core::http2::ClientRequest find;
        find.method = "GET";
        find.url = balance_management_base() + kBalanceManagementApiRoot +
                   "/bucket?logicalResource.id=" + share.person;
        const auto found = balance_client.send(find);
        if (!found.has_value() || found->status != 200) {
            spdlog::warn("chf: a share of {} waits, the balance system does not say whose it is",
                         settlement.charging_data_ref);
            return false;
        }
        if (const auto buckets = json::parse(found->body, nullptr, false); buckets.is_array()) {
            for (const auto& bucket : buckets) {
                if (bucket.is_object() && bucket.value("usageType", "monetary") == "monetary") {
                    bucket_id = bucket.value("id", "");
                    break;
                }
            }
        }
        if (bucket_id.empty()) {
            spdlog::warn("chf: no share for {}: the person has no balance here",
                         settlement.charging_data_ref);
            return true;
        }
    }
    bss_sid::AdjustBalance credit{};
    bss_sid::Quantity amount{};
    amount.amount = share.amount;
    credit.amount = amount;
    credit.bucket.emplace().id = bucket_id;
    credit.adjustType = "oneTime";
    credit.reason = "share of a price";
    credit.description = settlement.description + " (share)";
    credit.usageType = "monetary";
    sbi_core::http2::ClientRequest req;
    req.method = "POST";
    req.url = balance_management_base() + kBalanceManagementApiRoot + "/adjustBalance";
    req.headers.emplace("content-type", "application/json");
    if (!settlement.key.empty()) {
        req.headers.emplace("idempotency-key", settlement.key + step);
    }
    req.body = json(credit).dump();
    const auto resp = balance_client.send(req);
    if (!resp.has_value() || resp->status != 201) {
        spdlog::warn("chf: a share of {} is not booked yet", settlement.charging_data_ref);
        return false;
    }
    if (const auto booked = json::parse(resp->body, nullptr, false);
        booked.is_object() && booked.value("status", "") == "failed") {
        spdlog::error("chf: no share for {}: there is no balance {}",
                      settlement.charging_data_ref,
                      bucket_id);
    }
    return true;
}

static bool settle_use(sbi_core::http2::Client& balance_client, const Settlement& settlement);

bool send_settlement(sbi_core::http2::Client& balance_client, const Settlement& settlement) {
    if (settlement.reserved > 0.0 && !settle_use(balance_client, settlement)) {
        return false;
    }
    bool done = true;
    for (std::size_t i = 0; i < settlement.shares.size(); ++i) {
        done =
            give_share(
                balance_client, settlement, settlement.shares[i], ":share" + std::to_string(i)) &&
            done;
    }
    return done;
}

// The unreserve and then the debit, in this order: see finalize_subscriber_balance.
static bool settle_use(sbi_core::http2::Client& balance_client, const Settlement& settlement) {
    const bool included = !settlement.part.empty(); // ADR-1006: units, not money
    const std::string usage_type = included ? "included" : "monetary";
    double held_units = settlement.reserved;
    const bool undo = !settlement.undo_in_bucket.empty();
    // ADR-0307: the SHARED bucket when the subscriber belongs to one, else their own. Without an
    // answer not guessed: the money would be taken from the wrong one (ADR-0862).
    const auto bucket_id = undo       ? std::optional(settlement.undo_in_bucket)
                           : included ? std::optional(settlement.bucket)
                                      : find_bucket_id(balance_client, settlement.supi);
    if (!bucket_id.has_value()) {
        return false;
    }
    bss_sid::BucketRef bucket{};
    bucket.id = *bucket_id;

    // The answer's status, or nullopt without one.
    struct Answer {
        std::string status;
        bool replayed = false;
        std::string debited; // ADR-1000: the status of the debit made with it
        double amount = 0.0;
    };
    const auto post = [&](const char* resource,
                          const std::string& step,
                          const std::string& body,
                          double debit = 0.0) -> std::optional<Answer> {
        sbi_core::http2::ClientRequest req;
        req.method = "POST";
        req.url = balance_management_base() + kBalanceManagementApiRoot + resource;
        req.headers.emplace("content-type", "application/json");
        // ADR-0445/0446 increment 2: NOT a TMF654 field -- see finalize_subscriber_balance.
        req.headers.emplace("x-chf-charging-data-ref",
                            settlement.charging_data_ref + settlement.part);
        if (settlement.up_to && step == ":reserve") {
            req.headers.emplace("x-chf-take-up-to", "true");
        }
        if (!settlement.key.empty()) {
            req.headers.emplace("idempotency-key", settlement.key + step);
        }
        if (debit > 0.0) {
            req.headers.emplace("x-chf-debit", fmt::format("{}", debit));
        }
        req.body = body;
        const auto resp = balance_client.send(req);
        if (!resp.has_value() || resp->status != 201) {
            spdlog::warn("chf: settlement of {}{} not answered by the balance system (SUPI={})",
                         settlement.charging_data_ref,
                         step,
                         settlement.supi);
            return std::nullopt;
        }
        Answer answer;
        if (const auto parsed = json::parse(resp->body, nullptr, false); parsed.is_object()) {
            answer.status = parsed.value("status", "");
            if (included) {
                answer.amount =
                    parsed.value("amount", json::object()).value("amount", settlement.reserved);
            }
        }
        answer.replayed = resp->headers.find("x-idempotent-replay") != resp->headers.end();
        if (const auto it = resp->headers.find("x-debit-status"); it != resp->headers.end()) {
            answer.debited = it->second;
        }
        return answer;
    };

    if (undo) {
        // The same reservation again: it is made now, or was made before. Either way the answer
        // says whether the money is held.
        bss_sid::ReserveBalance again{};
        bss_sid::Quantity held{};
        held.amount = settlement.reserved;
        if (!settlement.unit.empty()) {
            held.units = settlement.unit;
        }
        again.amount = held;
        again.bucket = bucket;
        again.description = settlement.description;
        again.usageType = usage_type;
        again.relatedParty = the_user(settlement.supi);
        const auto reserved = post("/reserveBalance", ":reserve", json(again).dump());
        if (!reserved.has_value()) {
            return false;
        }
        if (reserved->status != "completed") {
            return true;
        }
        if (included) {
            held_units = reserved->amount;
        }
    }

    bss_sid::ReserveBalance unreserve_req{};
    bss_sid::Quantity unreserve_amount{};
    unreserve_amount.amount = -held_units;
    unreserve_req.amount = unreserve_amount;
    unreserve_req.bucket = bucket;
    unreserve_req.description = settlement.description + " (unreserve before commit)";
    unreserve_req.usageType = usage_type;
    unreserve_req.relatedParty = the_user(settlement.supi);
    // ADR-1000: the balance debits in the same step. Between two steps another member of a shared
    // balance could spend the money, and this use would have been for nothing.
    const auto unreserved = post(
        "/reserveBalance", ":unreserve", json(unreserve_req).dump(), undo ? 0.0 : settlement.debit);
    if (!unreserved.has_value()) {
        return false;
    }
    if (unreserved->status == "failed") {
        spdlog::error("chf: the balance of {} does not hold the {} reserved for {}",
                      settlement.supi,
                      settlement.reserved,
                      settlement.charging_data_ref);
    }
    if (undo) {
        return true; // it was never counted as spending
    }
    if (!unreserved->replayed && !included) {
        // From what was counted during the session to what it cost.
        report_spending(settlement.supi,
                        settlement.debit - settlement.counted.value_or(settlement.reserved));
    }

    // ADR-0297: the reservation was released in FULL above; only the consumed part is debited.
    if (settlement.debit <= 0.0) {
        spdlog::info("chf: finalize released {} with nothing consumed (SUPI={})",
                     settlement.reserved,
                     settlement.supi);
        return true;
    }
    const auto not_covered = [&settlement] {
        spdlog::error("chf: the balance of {} does not cover the debit of {} for {}",
                      settlement.supi,
                      settlement.debit,
                      settlement.charging_data_ref);
    };
    if (!unreserved->debited.empty()) {
        if (unreserved->debited == "failed") {
            not_covered();
        }
        return true;
    }
    // A balance system without that step.
    bss_sid::AdjustBalance adjust_req{};
    bss_sid::Quantity debit{};
    debit.amount = -settlement.debit;
    adjust_req.amount = debit;
    adjust_req.bucket = bucket;
    adjust_req.adjustType = "oneTime";
    adjust_req.description = settlement.description + " (commit)";
    adjust_req.usageType = usage_type;
    adjust_req.relatedParty = the_user(settlement.supi);
    const auto debited = post("/adjustBalance", ":debit", json(adjust_req).dump());
    if (!debited.has_value()) {
        return false;
    }
    if (debited->status == "failed") {
        not_covered();
    }
    return true;
}

void set_serving_network(CdrRecord& cdr, const nlohmann::json& attributes) {
    // ADR-0311: rendered "<mcc>-<mnc>" -- a stable, queryable string. The attribute itself is the
    // spec's own {mcc, mnc} object, which is correct for scope MATCHING (ADR-0303) but not for a
    // SQL column, so it is flattened here rather than storing JSON in a VARCHAR.
    if (const auto plmn = attributes.find("servingCNPlmnId");
        plmn != attributes.end() && plmn->is_object()) {
        const auto mcc = plmn->value("mcc", std::string{});
        const auto mnc = plmn->value("mnc", std::string{});
        if (!mcc.empty() && !mnc.empty()) {
            cdr.serving_plmn = mcc + "-" + mnc;
        }
    }
    if (const auto roaming = attributes.find("roaming");
        roaming != attributes.end() && roaming->is_boolean()) {
        cdr.is_roaming = roaming->get<bool>();
    }
}

std::optional<std::int64_t>
only_rating_group(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request) {
    std::optional<std::int64_t> only;
    if (request.multipleUnitUsage.has_value()) {
        for (const auto& usage : *request.multipleUnitUsage) {
            const auto rating_group = static_cast<std::int64_t>(usage.ratingGroup);
            if (only.has_value() && *only != rating_group) {
                return std::nullopt;
            }
            only = rating_group;
        }
    }
    return only;
}

namespace {

// What every CDR of a charging request has, whether anything in it is rated or not.
CdrRecord cdr_of(const std::string& ref,
                 const std::string& operation,
                 const std::string& supi,
                 const std::string& node_functionality,
                 const std::string& recording_network_function_id,
                 std::int64_t invocation_sequence_number,
                 std::optional<std::time_t> invocation_time_stamp,
                 const nlohmann::json& attributes) {
    CdrRecord cdr{};
    set_serving_network(cdr, attributes);
    // ADR-0344: the service this record charges for, and the block it came from. Without these
    // two the twenty-five charging types are detected and then thrown away at the last step --
    // which is exactly the bug this ADR set out to fix, one layer further down.
    if (const auto t = attributes.find("chargingInformationType");
        t != attributes.end() && t->is_string()) {
        cdr.charging_information_type = t->get<std::string>();
    }
    if (const auto p = attributes.find("_chargingInformationPayload"); p != attributes.end()) {
        cdr.service_charging_information = p->dump();
    }
    cdr.charging_data_ref = ref;
    cdr.invocation_sequence_number = invocation_sequence_number;
    cdr.service_type = "ConvergedCharging";
    cdr.operation = operation;
    cdr.subscriber_identifier = supi;
    cdr.nf_consumer_node_functionality = node_functionality;
    cdr.recording_network_function_id = recording_network_function_id;
    // Real TS 32.291 `invocationTimeStamp` the consumer actually sent, when the caller has it.
    // This used to be unconditionally system_clock::now(), which silently overwrote a real 3GPP
    // field with CHF's own write time -- a genuine defect: `recorded_at` (schema.doris.sql) is
    // already the write-time column, so the two were duplicating each other while the real event
    // time was lost. The now() path survives only as the disclosed fallback for callers with no
    // consumer-supplied event time (Diameter Gy, CAP -- see this function's header comment).
    cdr.invocation_time_stamp = invocation_time_stamp.value_or(
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    return cdr;
}

} // namespace

void write_converged_charging_cdr(chf::CdrWriter& cdr_writer,
                                  const std::string& ref,
                                  const std::string& operation,
                                  const std::string& supi,
                                  const std::string& node_functionality,
                                  const std::string& recording_network_function_id,
                                  std::int64_t invocation_sequence_number,
                                  const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage,
                                  const RatingResult& rating,
                                  bool reserved,
                                  std::optional<std::time_t> invocation_time_stamp,
                                  const nlohmann::json& attributes) {
    auto cdr = cdr_of(ref,
                      operation,
                      supi,
                      node_functionality,
                      recording_network_function_id,
                      invocation_sequence_number,
                      invocation_time_stamp,
                      attributes);
    cdr.rating_group = static_cast<std::int64_t>(usage.ratingGroup);
    if (reserved && rating.grant.has_value()) {
        cdr.granted_total_volume = rating.grant->totalVolume;
        cdr.granted_service_specific_units = rating.grant->serviceSpecificUnits;
    }
    if (usage.usedUnitContainer.has_value() && !usage.usedUnitContainer->empty()) {
        cdr.used_total_volume = usage.usedUnitContainer->front().totalVolume;
    }
    if (reserved && rating.cost.has_value()) {
        cdr.reserved_cost = rating.cost->value;
        cdr.reserved_cost_currency = rating.cost->unit;
    }
    // Real, disclosed gap: a Doris write failure does not block or fail the real charging
    // response CHF already committed to (the balance reservation above already happened) -- CDR
    // generation is best-effort in this build, matching this project's existing "no real
    // distributed-transaction guarantee across CHF's several real dependencies" disclosure (see
    // finalize_subscriber_balance's own comment for the balance-management analogue). ADR-0192:
    // CdrWriter::write() itself already catches every real Doris error surface and logs a
    // warning -- it never throws, so no try/catch is needed here (unlike the pre-migration
    // version, whose own client could throw mid-insert; see ADR-0192).
    cdr_writer.write(cdr);
}

void write_unrated_event_cdr(chf::CdrWriter& cdr_writer,
                             const std::string& ref,
                             const std::string& recording_network_function_id,
                             const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                             const std::string& operation) {
    auto attributes = collect_charging_attributes(request, {});
    // TS 32.256 5.2.2.5.2: "roamer in" is a UE of another network in this one, "roamer out" the
    // reverse; the network that serves it is the AMF's.
    if (const auto& registration = request.registrationChargingInformation;
        registration.has_value() && registration->userInformation.has_value() &&
        registration->userInformation->roamerInOut.has_value()) {
        attributes["roaming"] = true;
    }
    if (request.registrationChargingInformation.has_value() &&
        request.nfConsumerIdentification.nFPLMNID.has_value()) {
        attributes["servingCNPlmnId"] = *request.nfConsumerIdentification.nFPLMNID;
    }
    cdr_writer.write(cdr_of(ref,
                            operation,
                            request.subscriberIdentifier.value_or(""),
                            request.nfConsumerIdentification.nodeFunctionality.value,
                            recording_network_function_id,
                            request.invocationSequenceNumber,
                            sbi_core::parse_rfc3339_to_time_t(request.invocationTimeStamp),
                            attributes));
}

void write_rating_decision(chf::RatingDecisionStore& rating_decision_store,
                           const std::string& ref,
                           const std::string& supi,
                           const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage,
                           const RatingResult& rating,
                           bool reserved) {
    if (!rating.tariffId.has_value()) {
        return;
    }
    chf::RatingDecisionRecord decision{};
    decision.chargingDataRef = ref;
    decision.subscriberIdentifier = supi;
    decision.tariffId = *rating.tariffId;
    decision.tariffVersion = rating.tariffVersion;
    decision.ratingGroup = static_cast<std::int64_t>(usage.ratingGroup);
    // Real, disclosed gap (schema.postgres.sql's own header): balance-at-decision-time is not
    // captured here -- would need an extra bss/balance-management call on every rating decision,
    // not added this pass.
    decision.inputSnapshot = {
        {"chargingDataRef", ref},
        {"ratingGroup", usage.ratingGroup},
        {"offeringName", rating.offeringName.value_or("")},
        {"priceName", rating.priceName.value_or("")},
        {"reserved", reserved},
        {"unitPrice", rating.unitPrice},
        {"unitSize", rating.unitSize},
        {"grantedUnits", rating.grant.has_value() ? granted_units(*rating.grant) : 0.0},
        {"timestamp", sbi_core::format_rfc3339(std::chrono::system_clock::now())},
    };
    if (reserved && rating.cost.has_value()) {
        decision.ratedAmount = rating.cost->value;
        decision.currency = rating.cost->unit;
    }
    decision.ruleFiredId = *rating.tariffId;
    decision.acbrType = "appliedBillingCharge";
    decision.aiAdvisory = rating.aiAdvisory;
    rating_decision_store.record(decision);
}

void rate_exact_service_units(RatingResult& rating, std::uint64_t units) {
    if (!rating.grant.has_value() || rating.grant->serviceSpecificUnits.value_or(0) == 0) {
        return;
    }
    const auto priced = static_cast<double>(*rating.grant->serviceSpecificUnits);
    if (units == 0) {
        rating.grant.reset();
        rating.cost.reset();
        return;
    }
    rating.grant->serviceSpecificUnits = units;
    if (rating.cost.has_value() && rating.cost->value.has_value()) {
        rating.cost->value = *rating.cost->value * static_cast<double>(units) / priced;
    }
}

ChargeUsageResult
charge_one_usage(sbi_core::http2::Client& catalog_client,
                 sbi_core::http2::Client& balance_client,
                 chf::CdrWriter& cdr_writer,
                 chf::RatingDecisionStore& rating_decision_store,
                 chf::ChargingDataStore& charging_data_store,
                 opentelemetry::metrics::Counter<std::uint64_t>* grant_counter,
                 opentelemetry::metrics::Counter<std::uint64_t>* reserve_rejected_counter,
                 const std::string& ref,
                 const std::string& operation,
                 const std::string& supi,
                 const std::string& node_functionality,
                 const std::string& recording_network_function_id,
                 std::int64_t invocation_sequence_number,
                 const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage,
                 chf::AiQuotaSizer* ai_quota_sizer,
                 chf::QuotaFeatureStore* quota_feature_store,
                 std::optional<std::time_t> invocation_time_stamp,
                 const nlohmann::json& attributes,
                 chf::CatalogSnapshot* catalog_snapshot,
                 std::optional<std::uint64_t> exact_service_units,
                 bool used_is_interval) {
    ChargeUsageResult result;
    // ADR-0850: rate from what this customer bought.
    const bool by_customer = customer_products() != nullptr && !supi.empty();
    const auto customer =
        by_customer
            ? customer_products()->find(catalog_client, supi, /*ask_again=*/operation != "Update")
            : std::nullopt;
    result.service_denied = customer.has_value() && customer->blocked;
    if (result.service_denied) {
        result.balance_refused = true; // refused on every interface; Nchf also says why
        spdlog::info("chf: {} is suspended or terminated, nothing granted for {}", supi, ref);
    } else if (const auto end = by_customer && operation == "Update"
                                    ? charging_data_store.product_end(ref)
                                    : std::nullopt;
               end.has_value() && *end <= std::time(nullptr)) {
        // ADR-0986: a session is settled as a share of what it was granted, so it does not go on at
        // another price. The provisioning ends it, and the next one has the price of what is left.
        result.service_denied = true;
        result.balance_refused = true;
        spdlog::info("chf: the product of {} has ended, nothing more granted for {}", supi, ref);
    } else if (!by_customer || customer.has_value()) {
        // ADR-1003: a price can ask for a fact as "fact.<name>".
        auto with_facts = attributes;
        const auto subjects = fact_subjects(supi, attributes);
        if (catalog_snapshot == nullptr || !catalog_snapshot->ready() ||
            catalog_snapshot->uses_facts()) {
            for (const auto& [fact, value] : charging_data_store.pin_facts(ref, subjects).items()) {
                with_facts["fact." + fact] = value;
            }
        }
        result.rating = build_rating_grant(catalog_client,
                                           static_cast<std::int64_t>(usage.ratingGroup),
                                           supi,
                                           ai_quota_sizer,
                                           quota_feature_store,
                                           with_facts,
                                           catalog_snapshot,
                                           customer.has_value() ? &*customer : nullptr);
        if (const auto& refuse = result.rating.refuse; refuse.has_value()) {
            const auto now = unix_ms();
            const auto history = charging_data_store.facts().history(subjects, refuse->fact);
            if (charged_part(*refuse, history, now, now) > 0.0) {
                spdlog::info("chf: {} is refused for {}: {}", ref, supi, refuse->fact);
                if (refusal_observer() && !refuse->message.empty()) {
                    refusal_observer()(supi, refuse->fact, refuse->message);
                }
                result.rating = {};
                result.service_denied = true;
                result.balance_refused = true;
            }
        }
        if (result.rating.share > 0.0 && result.rating.share_to.empty()) {
            const auto person = attributes.find("NEF.externalIndividualIdentifier");
            if (person != attributes.end() && person->is_string()) {
                result.rating.share_to = person->get<std::string>();
            }
        }
        if (auto& condition = result.rating.condition; condition.has_value()) {
            condition->subjects = subjects;
            if (operation == "Event") { // over when it is charged
                const auto now = unix_ms();
                const auto part =
                    charged_part(*condition,
                                 charging_data_store.facts().history(subjects, condition->fact),
                                 now,
                                 now);
                result.rating.unitPrice *= part;
                if (result.rating.cost.has_value() && result.rating.cost->value.has_value()) {
                    *result.rating.cost->value *= part;
                }
                condition.reset();
            }
        }
    }
    if (customer.has_value() && result.rating.offeringId.has_value()) { // ADR-0986
        if (const auto end = customer->ends.find(*result.rating.offeringId);
            end != customer->ends.end()) {
            const std::int64_t left = std::max<std::int64_t>(1, end->second - std::time(nullptr));
            result.rating.validityTimeSec =
                std::min(result.rating.validityTimeSec.value_or(left), left);
            const bool free =
                !result.rating.cost.has_value() || result.rating.cost->value.value_or(0.0) == 0.0;
            if (free && result.rating.grant.has_value() && result.rating.grant->time.has_value()) {
                result.rating.grant->time =
                    std::min<std::int64_t>(*result.rating.grant->time, left);
            }
            charging_data_store.pin_product_end(ref, end->second);
        }
    }
    if (exact_service_units.has_value()) {
        rate_exact_service_units(result.rating, *exact_service_units);
    }

    // ADR-1006: from the included amounts first, and only what they do not cover is paid.
    bool by_included = false; // decided without money
    if (result.rating.included.has_value() && result.rating.grant.has_value() && !supi.empty()) {
        const auto amount = *result.rating.included;
        const auto wanted = granted_units(*result.rating.grant);
        const bool exact = exact_service_units.has_value();
        double taken = 0.0;
        bool failed = false;
        if (const auto bought =
                customer.has_value() ? customer->purchases : decltype(CustomerProfile::purchases){};
            bought.contains(result.rating.offeringId.value_or(""))) {
            for (const auto& purchase : bought.at(*result.rating.offeringId)) {
                if (taken > 0.0) {
                    break;
                }
                const auto bucket = bss_sid::included_bucket_id(purchase, amount.name);
                const auto which = fmt::format("{}:{}:{}:{}",
                                               invocation_sequence_number,
                                               usage.ratingGroup,
                                               usage.uPFID.value_or(""),
                                               bucket);
                const auto key = charging_data_store.reservation_key(ref, which);
                const auto got = take_included(balance_client,
                                               supi,
                                               bucket,
                                               wanted,
                                               bss_sid::unit_of(amount.kind),
                                               /*all=*/exact && amount.stop,
                                               static_cast<std::int64_t>(usage.ratingGroup),
                                               "Nchf_ConvergedCharging_" + operation + " " + ref,
                                               ref,
                                               key);
                if (!got.has_value()) {
                    charging_data_store.forget_reservation(ref, which);
                    failed = true;
                    break;
                }
                if (*got <= 0.0) {
                    continue;
                }
                ChargingDataStore::Grant grant{};
                grant.currency = result.rating.cost.has_value() ? result.rating.cost->unit
                                                                : std::optional<std::string>();
                grant.rating_group = static_cast<std::int64_t>(usage.ratingGroup);
                grant.upf = usage.uPFID.value_or("");
                grant.free_below = result.rating.free_below;
                grant.included = *got;
                grant.included_unit = bss_sid::unit_of(amount.kind);
                grant.included_bucket = bucket;
                if (result.rating.condition.has_value()) {
                    grant.condition = to_json(*result.rating.condition).dump();
                }
                if (charging_data_store.add_grant(ref, key, grant).undone) {
                    failed = true;
                    break;
                }
                if (auto* outbox = settlement_outbox(); outbox != nullptr) {
                    outbox->forget_undo(key);
                }
                taken = *got;
            }
        }
        spdlog::info("chf: {} takes {} of {} {} that {} includes as {}{} (ratingGroup={})",
                     supi,
                     taken,
                     wanted,
                     bss_sid::unit_of(amount.kind),
                     result.rating.offeringName.value_or(""),
                     amount.name,
                     amount.stop ? ", which ends there" : "",
                     usage.ratingGroup);
        if (failed) {
            by_included = true; // not known what is left: neither free nor paid
            result.reserved = false;
        } else if (taken >= wanted || (taken > 0.0 && !exact)) {
            set_units(*result.rating.grant, taken);
            take_part(result.rating, 0.0);
            by_included = true;
            result.reserved = true;
        } else if (amount.stop) {
            by_included = true;
            result.balance_refused = true;
            result.reserved = false;
        } else if (taken > 0.0) {
            take_part(result.rating, (wanted - taken) / wanted);
        }
    }

    if (by_included) {
        if (!result.reserved && reserve_rejected_counter != nullptr) {
            reserve_rejected_counter->Add(1);
        }
    } else if (result.rating.cost.has_value() && !supi.empty()) {
        // The payment mode of the session's first charge holds until it ends: what was reserved on
        // a balance must be settled on it.
        const bool postpaid =
            charging_data_store.pin_postpaid(ref, customer.has_value() && customer->postpaid);
        // ADR-0888: the CHF that does this request again, after this one died, asks for the same
        // reservation and adds it once.
        auto which = fmt::format(
            "{}:{}:{}", invocation_sequence_number, usage.ratingGroup, usage.uPFID.value_or(""));
        auto reservation = charging_data_store.reservation_key(ref, which);
        const auto reserve = [&] {
            return postpaid ? ReserveOutcome::Reserved
                            : reserve_subscriber_balance(balance_client,
                                                         supi,
                                                         *result.rating.cost,
                                                         "Nchf_ConvergedCharging_" + operation +
                                                             " " + ref,
                                                         ref,
                                                         reservation);
        };
        auto outcome = reserve();
        if (outcome == ReserveOutcome::Refused && result.rating.unitsPerGrant > 1) {
            // ADR-0989: too little for several minutes at once can be enough for one.
            // A repeat of this request is refused the same and comes here again, with the same
            // keys.
            scale_time_grant(result.rating, 1);
            which += ":one";
            reservation = charging_data_store.reservation_key(ref, which);
            outcome = reserve();
        }
        if (outcome == ReserveOutcome::Failed) {
            charging_data_store.forget_reservation(ref, which); // it is undone, see there
        }
        result.reserved = outcome == ReserveOutcome::Reserved;
        result.balance_refused = outcome == ReserveOutcome::Refused;
        if (result.reserved) {
            // ADR-0297: what those units WERE goes in with the money. Release cannot compute a
            // consumed fraction from a monetary total alone, and reconstructing the grant later
            // would mean re-rating against a catalog that may have changed since. ADR-0304: time
            // too, so a duration grant can be finalized proportionally.
            ChargingDataStore::Grant grant{
                .amount = *result.rating.cost->value,
                .currency = result.rating.cost->unit,
                .rating_group = static_cast<std::int64_t>(usage.ratingGroup),
                .pool_octets_per_second = result.rating.poolOctetsPerSecond,
                .pool_octets_per_service_unit = result.rating.poolOctetsPerServiceUnit};
            if (const auto& units = result.rating.grant) {
                grant.octets = static_cast<double>(units->totalVolume.value_or(0));
                grant.service_units = static_cast<double>(units->serviceSpecificUnits.value_or(0));
                grant.seconds = static_cast<double>(units->time.value_or(0));
            }
            if (usage.usedUnitContainer.has_value()) { // ADR-0950
                grant.used = 0.0;
                for (const auto& used : *usage.usedUnitContainer) {
                    *grant.used += static_cast<double>(
                        grant.octets > 0    ? used.totalVolume.value_or(0)
                        : grant.seconds > 0 ? static_cast<std::int64_t>(used.time.value_or(0))
                                            : used.serviceSpecificUnits.value_or(0));
                }
            }
            grant.used_is_interval = used_is_interval;
            grant.upf = usage.uPFID.value_or("");
            if (!result.rating.share_to.empty()) { // ADR-1001
                grant.share = result.rating.share;
                grant.share_to = result.rating.share_to;
            }
            grant.free_below = result.rating.free_below;
            if (result.rating.condition.has_value()) {
                grant.condition = to_json(*result.rating.condition).dump();
            }
            const auto added = charging_data_store.add_grant(ref, reservation, grant);
            if (added.spent.has_value()) {
                report_spending(supi, *added.spent);
            }
            if (added.undone) { // ADR-0958: this took so long that the money went back
                spdlog::warn("chf: the reservation of {} for {} was undone before it was counted",
                             supi,
                             ref);
                result.reserved = false;
            } else if (auto* outbox = settlement_outbox(); outbox != nullptr && !postpaid) {
                outbox->forget_undo(reservation);
            }
        }
        if (!result.reserved && reserve_rejected_counter != nullptr) {
            reserve_rejected_counter->Add(1);
        }
    }
    if (result.reserved && result.rating.grant.has_value() && grant_counter != nullptr) {
        grant_counter->Add(1);
    }

    write_converged_charging_cdr(cdr_writer,
                                 ref,
                                 operation,
                                 supi,
                                 node_functionality,
                                 recording_network_function_id,
                                 invocation_sequence_number,
                                 usage,
                                 result.rating,
                                 result.reserved,
                                 invocation_time_stamp,
                                 attributes); // ADR-0311: persist servingCNPlmnId / roaming
    write_rating_decision(rating_decision_store, ref, supi, usage, result.rating, result.reserved);

    // P4.8 (ADR-0074): record this request's own real reported usage as history for the NEXT
    // prediction -- only when usage was actually reported (Create has none yet, real TS 32.291
    // state) and a QuotaFeatureStore was actually supplied (Diameter/CAP callers pass nullptr,
    // see this function's own header comment).
    if (quota_feature_store != nullptr && !supi.empty() && usage.usedUnitContainer.has_value() &&
        !usage.usedUnitContainer->empty()) {
        const auto now_unix =
            static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
        std::optional<double> granted_total_volume;
        if (result.reserved && result.rating.grant.has_value() &&
            result.rating.grant->totalVolume.has_value()) {
            granted_total_volume = static_cast<double>(*result.rating.grant->totalVolume);
        }
        quota_feature_store->record_usage(
            supi,
            static_cast<std::int64_t>(usage.ratingGroup),
            static_cast<double>(usage.usedUnitContainer->front().totalVolume.value_or(0)),
            granted_total_volume,
            now_unix);
    }

    return result;
}

sbi_gen::SpendingLimitStatus
build_spending_limit_status(const sbi_gen::SpendingLimitContext& context,
                            PolicyCounterConfigStore& config_store) {
    sbi_gen::SpendingLimitStatus status{};
    status.supi = context.supi;
    status.notifId = context.notifId;
    status.expiry = context.expiry;
    status.supportedFeatures = context.supportedFeatures;

    json status_infos = json::object();
    if (context.policyCounterIds.has_value()) {
        for (const auto& counter_id : *context.policyCounterIds) {
            sbi_gen::PolicyCounterInfo info{};
            info.policyCounterId = counter_id;
            info.currentStatus =
                config_store.status_for(context.supi.value_or(""), counter_id).value_or("unknown");
            status_infos[counter_id] = info;
        }
    }
    status.statusInfos = status_infos;
    return status;
}

} // namespace chf
