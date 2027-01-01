#pragma once

// P4.5/ADR-0060 (Stage 3): the single, shared charging code path CHARGING_PROMPT.md's own P4.5
// explicitly demands ("normalising to the SAME internal JSON representation used by the 5G
// path... prove the single-code-path property with a test that charges an identical usage event
// arriving via Gy and via Nchf and asserts an identical rated result"). Every real decision this
// module makes (rating, balance reservation, CDR write, RatingDecision audit) is IDENTICAL
// regardless of whether the caller is `Nchf_ConvergedCharging`'s real HTTP handler (main.cpp) or
// the real Diameter Gy CCR handler (diameter_server.cpp) -- both call these same functions, not
// two parallel implementations that happen to look similar. `MultipleUnitUsage`/
// `MultipleUnitInformation` (TS 32.291's own real types) are themselves already protocol-neutral --
// Gy's own CCR/CCA AVPs are translated into/out of these same types at the Diameter boundary
// (diameter_server.cpp), not given a second, separate internal representation.
//
// Extracted from main.cpp (previously anonymous-namespace-local, HTTP-handler-only) so
// diameter_server.cpp can call the identical functions.

#include "sbi_core/http2_client.hpp"
#include "sbi_core/metrics.hpp"

#include <cstdint>
#include <ctime>
#include <functional>
#include <optional>
#include <string>

// TS29594_Nchf_SpendingLimitControl's own types now live in TS26510_CommonData_grp.hpp -- see
// stores.hpp's own comment (ADR-0072).
#include "TS26510_CommonData_grp.hpp"
#include "ai_inference.hpp"
#include "bss_sid/balance.hpp"
#include "bss_sid/included_amount.hpp"
#include "bss_sid/product.hpp"
#include "catalog_snapshot.hpp"
#include "cdr.hpp"
#include "charging_condition.hpp"
#include "customer_products.hpp"
#include "rating_decision_store.hpp"
#include "rating_evidence.hpp"
#include "settlement.hpp"
#include "stores.hpp"
#include "unit_pooling.hpp"

namespace chf {

// CHF's own client base URLs/paths for its two real BSS-layer dependencies (ADR-0047/ADR-0056).
// Real, disclosed bug found and fixed while live-verifying the P4.5/ADR-0061 docker-compose.yml
// fix: these were hardcoded to 127.0.0.1, which only works when every NF runs on the same host
// (this project's own original lab convention) -- it can never work once product-catalog/
// balance-management are separate containers, since 127.0.0.1 inside CHF's own container is CHF
// itself, not another container. Same getenv-based-config precedent as every other CHF connection
// string (chf_redis_conninfo/chf_doris_options/chf_rating_postgres_conninfo, main.cpp) --
// CHF_PRODUCT_CATALOG_BASE/CHF_BALANCE_MANAGEMENT_BASE, defaulting to the same real 127.0.0.1 URLs
// for same-host lab runs so nothing existing breaks.
std::string product_catalog_base();
std::string balance_management_base();
constexpr const char* kProductCatalogApiRoot = "/tmf-api/productCatalogManagement/v4";
constexpr const char* kBalanceManagementApiRoot = "/tmf-api/prepayBalanceManagement/v4";

// P4.3 (ADR-0057): a rating decision is now a real (GrantedUnit, cost) pair -- the quantity of
// service granted (e.g. 5GB) AND its real monetary cost (e.g. $20), confirmed as two genuinely
// separate real TMF620 fields on ProductOfferingPrice (`unitOfMeasure` vs `price`), not something
// this project invented a split for. `cost` is nullopt when the matched price has no `price`
// field set (a real, valid TMF620 state -- not every price is monetary), in which case no real
// balance reservation is attempted for this grant (same as before this ADR).
// P4.5/ADR-0060 (E5): tariffId/tariffVersion/offeringName/priceName added so callers can write a
// real RatingDecision audit row (principle 2: "every charge is explainable") without a second
// lookup -- empty when no offering/price was matched (nothing was rated, nothing to audit).
struct RatingResult {
    std::optional<sbi_gen::GrantedUnit> grant;
    std::optional<bss_sid::Money> cost;
    std::optional<std::string> tariffId;
    std::optional<std::string> tariffVersion;
    std::optional<std::string> offeringId;
    std::optional<std::string> offeringName;
    std::optional<std::string> priceName;
    // ADR-0867: the catalogue's price and the octets, seconds or service units it is for, as they
    // were before any quota sizing. For calculating the charge again.
    double unitPrice = 0.0;
    double unitSize = 0.0;
    // ADR-0072 (gap-closure: real N40 product-configurability). Real TS 32.291
    // MultipleUnitInformation quota-policy fields (§ struct MultipleUnitInformation), populated
    // from the matched ProductOfferingPrice's own real `prodSpecCharValueUse` characteristics (see
    // find_characteristic_value's own comment for why TMF620's generic characteristic mechanism,
    // not a native TMF620 field, is the real, correct place for these 3GPP-charging-specific
    // values to live on a TM Forum resource). std::nullopt when the matched price doesn't
    // configure that particular characteristic -- a real, valid "operator didn't set a policy for
    // this" state, not an error.
    // ADR-0330: the operator's unit-pooling rates from this price's `unitPooling` characteristic,
    // so a Release can draw voice or event usage against a volume allowance at the rate the
    // product was sold under. Both zero when the price does not configure pooling, which leaves
    // every existing offering's behaviour untouched.
    double poolOctetsPerSecond = 0.0;
    double poolOctetsPerServiceUnit = 0.0;
    // ADR-0989: a price for a time (a minute of a call) can be granted several times at once, by
    // its `unitsPerGrant` characteristic, so that a call does not come back every minute.
    int unitsPerGrant = 1;
    // ADR-1001: the part of the price, 0 to 1, that the person whom the request is about gets.
    double share = 0.0;
    // ADR-1003: a use that is shorter costs nothing (`freeBelowSeconds`), and whether the cheapest
    // of all that the customer has is taken in place of the first (`cheapest`).
    double free_below = 0.0;
    bool cheapest = false;
    std::string share_to; // the balance the price names; empty: that person
    // ADR-1003: the price is charged only while, or if, this is so.
    std::optional<ChargingCondition> condition;
    std::optional<ChargingCondition> refuse; // `refuseIf`: nothing is served, now and later
    // ADR-1006: so much of it is in the product; the price is for what goes beyond.
    std::optional<bss_sid::IncludedAmount> included;
    std::optional<std::int64_t> validityTimeSec;
    std::optional<std::int64_t> quotaHoldingTimeSec;
    std::optional<std::int64_t> volumeQuotaThreshold;
    std::optional<std::int64_t> timeQuotaThreshold;
    std::optional<std::int64_t> unitQuotaThreshold;
    // P4.8 (ADR-0074): present only when AiQuotaSizer actually adjusted this grant -- model
    // id/version, input feature vector, predicted usage, and the deterministic clamp that was
    // applied. std::nullopt in every other case (AI disabled, cold start, non-volume grant,
    // latency budget exceeded) -- a real, valid "no advisory" state, not an error. Flows straight
    // into RatingDecisionRecord::aiAdvisory (write_rating_decision below) for governance logging.
    std::optional<nlohmann::json> aiAdvisory;
};

// UPDATE (ADR-0072, gap-closure: real N40 product-configurability). Real, fixed correctness gap:
// this used to pick the first Active/isSellable ProductOffering with a price REGARDLESS of the
// request's own real `ratingGroup` -- meaning every rating group billed identically, real
// per-service/per-product differentiation never actually happened despite CHF->product-catalog
// wiring existing since ADR-0048. Now real-matches on a `ratingGroup` characteristic
// (`prodSpecCharValueUse`, see find_characteristic_value's own comment) -- the FIRST
// Active/isSellable offering whose price's own `ratingGroup` characteristic value equals
// `rating_group` wins; a price with no `ratingGroup` characteristic configured is never matched
// (real, disclosed: an unconfigured price grants nothing for any rating group, rather than
// ambiguously matching everything). Falls back to granting nothing (schema-valid empty grant,
// same as always) if no price configures this rating group.
//
// Also populates RatingResult's own real quota-policy fields (validityTimeSec/
// quotaHoldingTimeSec/volumeQuotaThreshold/timeQuotaThreshold/unitQuotaThreshold) from the SAME
// matched price's own `prodSpecCharValueUse` entries, when configured.
//
// No OAuth2 token needed: product-catalog is mTLS-only (ADR-0047), same trust boundary the client
// cert already provides.
//
// Unit conversion is real but deliberately narrow: TS 32.291's GrantedUnit has no generic "amount
// + unit string" field the way TMF620's Quantity does -- totalVolume/uplinkVolume/downlinkVolume
// are raw octet counts (TS 32.298's own CDR volume fields are octet-counted, confirmed by their
// Uint64 typing with no separate unit field), time is raw seconds. Only "GB"/"MB" (decimal,
// matching 3GPP's own octet-counting convention, not binary GiB/MiB) convert to totalVolume; any
// other unit string falls back to serviceSpecificUnits carrying the raw amount unconverted --
// disclosed as a real but narrow conversion, not a general unit-aware rating engine.
//
// P4.8 (ADR-0074): supi/ai_quota_sizer/quota_feature_store are all optional (default empty/
// nullptr -- every existing caller before this ADR keeps compiling and behaving identically).
// When all three are real (non-empty supi, an enabled AiQuotaSizer, a QuotaFeatureStore with
// prior history for this SUPI+ratingGroup) AND the matched price grants totalVolume (the
// "narrow conversion" case above -- serviceSpecificUnits grants are not AI-adjusted, a real,
// disclosed scope choice, not an oversight), the AI-predicted usage is turned into a
// DETERMINISTIC multiplier clamped to [0.5x, 2.0x] of the price-configured grant and applied to
// it -- see charging_engine.cpp's own implementation comment for the exact deterministic rule.
// "This model informs the decision. The deterministic rating engine makes it."
// ADR-0303 (C7 of ADR-0300, user-directed): the attributes a charging request actually carries,
// flattened into one JSON object so an offering can be scoped by ANY of them.
//
// User direction: "10GB is usable on Slice ID 1 OR 5GB on Slice ID 10 OR UPF ID 5. Ideally any
// attribute coming to CHF on N40/N28 shall be used for Charging and model product." That is not a
// slice feature -- it is a general requirement that the rating decision see the request, not just
// its `ratingGroup`.
//
// Every key here is a REAL field of the TS 32.291 request, named exactly as the spec names it, so
// a catalog scope written against the specification matches without a translation table:
//   from MultipleUnitUsage:              ratingGroup, uPFID
//   from PDUSessionChargingInformation.pduSessionInformation:
//                                        sNSSAI, dnnId, ratType, chargingCharacteristics,
//                                        hPlmnId, servingCNPlmnId, pduSessionID
//   from the request itself:             subscriberIdentifier, tenantIdentifier
//   DERIVED (ADR-0305):                  roaming -- servingCNPlmnId != hPlmnId, omitted when
//                                        either operand is absent, so a roaming-scoped offering
//                                        never matches a request that cannot answer the question
//
// Absent fields are simply absent from the object -- an offering that constrains an attribute the
// request does not carry does not match, which is the correct outcome rather than a silent pass.
nlohmann::json
collect_charging_attributes(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                            const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage);

// The value of a price's characteristic, by its name.
std::optional<nlohmann::json> find_characteristic_value(
    const std::vector<bss_sid::ProductSpecificationCharacteristicValueUse>& characteristics,
    const std::string& name);

// ADR-0303: does `attributes` satisfy an offering price's own `chargingScope` characteristic?
//
// `chargingScope` is a JSON object of attribute-name -> required value, stored as a TMF620
// `prodSpecCharValueUse` characteristic -- catalog DATA, not code, which is principle P7 and the
// reason slice ids are never compiled in. Semantics, chosen to be the least surprising:
//   * every key present in the scope must match the request's value for that attribute;
//   * a scope value that is an ARRAY matches if the request's value equals ANY element (that is
//     what makes "usable on slice 1 or slice 10" one offering rather than two);
//   * an attribute the request does not carry never matches a scope that constrains it;
//   * an EMPTY or absent scope constrains nothing and matches everything, which is exactly the
//     behaviour every already-configured offering had before this existed -- so no existing
//     catalog entry changes meaning.
bool charging_scope_matches(const nlohmann::json& scope, const nlohmann::json& attributes);

// ADR-0309 (C4 of ADR-0300): does an offering price's `ratingGroup` characteristic cover this
// request's rating group?
//
// A voice+data bundle is one product that applies to SEVERAL rating groups -- voice and data
// arrive on different ones. Until now the characteristic had to be a single integer equal to the
// request's, so one offering served exactly one rating group and a combined bundle had to be
// modelled as two separate products that could drift apart in price, validity and lifecycle.
//
// An ARRAY now means any-of, the identical semantics `charging_scope_matches` already gives array
// values -- deliberately the same rule in both places, because two different meanings for "an
// array in a catalog characteristic" is the kind of inconsistency an operator discovers the
// expensive way. A single integer keeps working exactly as before.
bool rating_group_matches(const nlohmann::json& characteristic, std::int64_t rating_group);

// ADR-0446 (increment 1, step 3): `catalog_snapshot`, when non-null AND `ready()`, is consulted
// INSTEAD of making the live `GET /productOffering` + per-candidate `GET /productOfferingPrice/
// {id}` calls this function made unconditionally before -- removing the N+1 SBI round-trips
// ADR-0445 found (finding #1), without changing which offering/price wins or what gets granted.
// Every business rule (isSellable/Active/ratingGroup/chargingScope/unitOfMeasure) is applied by the
// same `try_rate_against` helper regardless of where the (offering, price) pair came from, so the
// snapshot cannot silently change a rating outcome, only how the catalog data for it was fetched.
// A null or not-yet-`ready()` snapshot falls back to the exact pre-existing live-fetch behaviour,
// byte-for-byte unchanged (including its own short-circuiting -- no extra fetches, no behaviour
// change for a caller that passes no snapshot at all, e.g. an existing test).
// ADR-0850: with a `customer`, only that customer's offerings are candidates, in the customer's
// order; without one, the whole catalogue, first match first.
RatingResult build_rating_grant(sbi_core::http2::Client& catalog_client,
                                std::int64_t rating_group,
                                const std::string& supi = "",
                                AiQuotaSizer* ai_quota_sizer = nullptr,
                                QuotaFeatureStore* quota_feature_store = nullptr,
                                const nlohmann::json& attributes = nlohmann::json::object(),
                                CatalogSnapshot* catalog_snapshot = nullptr,
                                const CustomerProfile* customer = nullptr);

// P4.3 (ADR-0057): CHF as a real HTTP client of bss/balance-management (ADR-0056) -- reserves
// `cost` against the real per-subscriber Bucket keyed by SUPI (this project's own disclosed
// convention: no real customer-to-bucket provisioning system exists, see
// bss/balance-management's own file header). Returns false if the reservation was rejected
// (insufficient balance, or no bucket exists yet for this SUPI -- same real business outcome
// either way) -- callers must not grant units when this returns false, the real prepaid-
// enforcement point this ADR closes (ADR-0048/0050's own disclosed "no balance/wallet deduction"
// gap).
// ADR-0307 (C1): which balance bucket this subscriber's usage actually draws from.
//
// Until now the answer was always the subscriber themselves -- `bucket.id = supi`, which is why
// README listed shared/family/group bundles as Not supported. Now: if the subscriber belongs to an
// ACTIVE shared bucket (TMF654 `isShared` + `relatedParty`, queried through the standard
// `?relatedParty.id=` collection filter), usage is reserved and debited against THAT bucket, so a
// family's members genuinely draw down one allowance. Otherwise the SUPI is the bucket id exactly
// as before.
//
// Returns the supi unchanged on any lookup failure. That fallback is deliberate and is the safe
// direction: a balance-management hiccup then charges the subscriber's own bucket, which may fail
// for insufficient funds, rather than silently charging nothing -- and it never charges a DIFFERENT
// family's bucket, which is the outcome that would be unrecoverable.
std::string resolve_bucket_id(sbi_core::http2::Client& balance_client, const std::string& supi);

// ADR-0445/0446 increment 2: `charging_data_ref` is sent as the `x-chf-charging-data-ref` HTTP
// header (never a TMF654 body field -- bss_sid::ReserveBalance's real wire shape has no
// characteristics/extension-point array the way ProductOfferingPrice does, so there is no
// spec-conformant body field to carry it in). balance-management stores it in
// `reserve_balance.charging_data_ref` -- a column that has existed in the schema since
// deploy/db/charging/40-balance.sql with its own index, genuinely never populated by any code
// until this change (found while building this increment, not assumed). This is what makes
// "how much has this session reserved so far" (today: ChargingDataStore's Valkey HINCRBYFLOAT
// only) recoverable from PostgreSQL: SUM(amount_value) WHERE charging_data_ref = ref.
// ADR-0830: Refused is balance-management's own answer (the account cannot cover the amount);
// Failed is no usable answer from it.
enum class ReserveOutcome { Reserved, Refused, Failed };

ReserveOutcome reserve_subscriber_balance(sbi_core::http2::Client& balance_client,
                                          const std::string& supi,
                                          const bss_sid::Money& cost,
                                          const std::string& description,
                                          const std::string& charging_data_ref,
                                          const std::string& key);

// ADR-1071: takes out of the records of postpaid customers what this bill does not ask for. Their
// own bill (`balance` is empty) has no use that a shared balance paid; the bill of a shared balance
// has only what it paid. Records of prepaid customers stay. false: it is not known who paid.
bool keep_what_this_bill_asks_for(std::vector<CdrRecord>& cdrs,
                                  sbi_core::http2::Client& balance_client,
                                  CustomerProducts& customers,
                                  const std::string& balance);

// P4.3 (ADR-0057): Release-time finalization -- unreserves everything this session held and turns
// `amount_to_debit` of it into a real, permanent debit. See charging_engine.cpp's own comment for
// the real order-dependent unreserve-then-debit bug this function's implementation was fixed for.
//
// ADR-0297: `amount_to_debit` is a SEPARATE parameter from `total_reserved` -- that separation is
// the whole fix. Before it, the two were necessarily equal and a subscriber who used 1 GB of a
// 5 GB reservation was charged for 5 GB. The reservation must still be released in full (it is
// what the subscriber's balance is actually holding), but only what was consumed may be debited.
// A caller that genuinely cannot measure consumption passes the full reserved total and says why.
// ADR-0950: `counted` is what the spending counters have for the session (get_counted).
// ADR-0445/0446 increment 2: charging_data_ref sent as x-chf-charging-data-ref on the unreserve
// call (the debit call below it doesn't carry one -- adjust_balance has no such column, and a
// permanent debit is not what the recovery query above needs to find).
void finalize_subscriber_balance(sbi_core::http2::Client& balance_client,
                                 const std::string& supi,
                                 double total_reserved,
                                 double amount_to_debit,
                                 const std::string& description,
                                 const std::string& charging_data_ref,
                                 bool postpaid,
                                 const Counted& counted,
                                 // ADR-1001: from `amount_to_debit`, for another person.
                                 const std::vector<Share>& shares = {});
// ADR-1006: the same for the included amounts that the session holds: what was used of them is
// gone, the rest goes back. `parts` as settlement_parts gives them, empty when nothing was used.
void settle_included(sbi_core::http2::Client& balance_client,
                     const SessionGrants& grants,
                     const std::string& supi,
                     const std::string& charging_data_ref,
                     const std::string& description,
                     const std::vector<SettlementInputs>& parts);
// ADR-0862: with an outbox, finalize_subscriber_balance throws when Valkey does not take the
// settlement, and what the balance does not answer is repeated. Set before the NF starts serving.
void set_settlement_outbox(SettlementOutbox* outbox);
// One attempt; false when the balance system did not answer all of it. Safe to repeat with a key.
bool send_settlement(sbi_core::http2::Client& balance_client, const Settlement& settlement);

// ADR-0297: what fraction of a session's grant was actually consumed, and therefore what part of
// its reservation may be debited.
//
// Volume and service-specific units are proportioned INDEPENDENTLY against their own grants and
// the results combined by weighting each dimension by nothing more than its own share of the
// grant -- because this project's rating engine grants exactly one dimension per rating group, a
// real session normally exercises exactly one branch here, and the mixed case is handled rather
// than assumed away.
//
// Clamped to [0, total_reserved]: usage exceeding the grant cannot debit more than was reserved
// (the subscriber's balance never held more than that), and a missing or zero grant means no
// proportion can be computed, in which case the FULL reserved amount is returned rather than zero
// -- failing toward charging what was reserved, not toward giving usage away.
// ADR-0528 (REVIEW-5ae0ef1 CHG-01, guardrail 7): the AI quota model may enlarge or shrink a volume
// grant within [min_multiplier, max_multiplier] of the price-configured base, and the money
// reserved for it scales by exactly the multiplier applied -- so reserved / granted, and with
// proportional_debit the price per octet, stays the ProductOfferingPrice's. The model informs the
// size of the grant; the price is never its to change.
struct AiScaledGrant {
    std::uint64_t volume = 0;
    double cost = 0.0;
    double multiplier = 1.0; // applied: volume / base_volume
};
AiScaledGrant ai_scaled_grant(std::uint64_t base_volume,
                              double base_cost,
                              double predicted_usage,
                              double min_multiplier,
                              double max_multiplier);

// ADR-0970: no more than `max_volume` octets are granted at once, so a session comes back for the
// next part and a new speed or price reaches it. The part costs a whole number of micro-units of
// money (ADR-0445), so that the parts of a session add up to the price exactly; it is the largest
// such part. 0: no limit.
struct LimitedGrant {
    std::uint64_t volume = 0;
    double cost = 0.0;
};
LimitedGrant limited_grant(std::uint64_t volume, double cost, std::uint64_t max_volume);

// `max_volume_grant_megabytes` of config/chf.json, in octets. Read once.
std::uint64_t max_volume_grant();

double proportional_debit(double total_reserved,
                          double granted_volume,
                          double used_volume,
                          double granted_service_units,
                          double used_service_units,
                          // ADR-0304: the time dimension. Defaulted to zero so every existing
                          // caller keeps its exact behaviour; a session with no duration grant
                          // proportions on the dimensions it does have, as before.
                          double granted_time = 0.0,
                          double used_time = 0.0);

// ADR-0311: who served this usage, and whether that made it roaming, from the request's attributes.
void set_serving_network(CdrRecord& cdr, const nlohmann::json& attributes);

// ADR-0853: the rating group of a request that reports exactly one.
std::optional<std::int64_t>
only_rating_group(const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request);

// ADR-0895: the CDR of a one-time event that asks for no units, such as a registration: "A CHF CDR
// shall be generated by the CHF for each received Charging Data Request [Event]" (TS 32.256
// 5.2.3.2.2). It has no rating group and no cost, so it is on no bill.
// ADR-0919: also the first CDR ("Create") of a visitor's session, charged by QoS flow.
void write_unrated_event_cdr(chf::CdrWriter& cdr_writer,
                             const std::string& ref,
                             const std::string& recording_network_function_id,
                             const sbi_gen::ChargingDataRequest_Nchf_ConvergedCharging& request,
                             const std::string& operation = "Event");

// P4.4/ADR-0058: writes one real CDR row (chf::CdrRecord, see cdr.hpp) per MultipleUnitUsage
// entry -- every field here is either a real TS 32.291 value already flowing through the caller,
// or a real ADR-0057 rating-engine output (grant/cost), not fabricated. Shared between every
// caller of charge_one_usage below.
//
// `invocation_time_stamp` is the real TS 32.291 `invocationTimeStamp` the consumer actually sent,
// already parsed to a time_t (sbi_core::parse_rfc3339_to_time_t). Pass std::nullopt when the
// caller genuinely has no consumer-supplied event time -- the Diameter Gy and CAP paths do, since
// neither RFC 4006 CCR handling nor cap_server.cpp decodes an event timestamp in this build --
// and the CDR falls back to write time, which is what every caller did unconditionally before.
// That fallback is a real, disclosed approximation, not a claim the consumer sent this value.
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
                                  std::optional<std::time_t> invocation_time_stamp = std::nullopt,
                                  // ADR-0311: the request's own attributes, so `serving_plmn` and
                                  // `is_roaming` are PERSISTED on the CDR. Without them a roaming
                                  // partner's usage cannot be selected for a TAP OUT batch later
                                  // -- the information exists at charging time and was simply
                                  // never written down.
                                  const nlohmann::json& attributes = nlohmann::json::object());

// P4.5/ADR-0060 (E5): writes one real RatingDecision audit row per MultipleUnitUsage entry that
// was actually rated (rating.tariffId has a value) -- an unmatched offering/price is not a
// "decision" worth auditing (nothing was explained because nothing was rated). Shared between
// every caller of charge_one_usage below.
void write_rating_decision(chf::RatingDecisionStore& rating_decision_store,
                           const std::string& ref,
                           const sbi_gen::MultipleUnitUsage_Nchf_ConvergedCharging& usage,
                           const RatingResult& rating,
                           bool reserved);

// ADR-0848: scales a service-unit grant and its cost to exactly `units`. A grant in octets or
// seconds is left as it is.
void rate_exact_service_units(RatingResult& rating, std::uint64_t units);

struct ChargeUsageResult {
    RatingResult rating;
    bool reserved = true;
    bool balance_refused = false; // ADR-0830: resultCode QUOTA_LIMIT_REACHED
    bool service_denied = false;  // ADR-0876: resultCode END_USER_SERVICE_DENIED
};

// The single, shared code path: rating, balance reservation, CDR write, RatingDecision audit --
// called identically by Nchf_ConvergedCharging's real HTTP Create/Update handlers (main.cpp) and
// the real Diameter Gy CCR handler (diameter_server.cpp).
//
// P4.8 (ADR-0074): ai_quota_sizer/quota_feature_store default to nullptr -- the Diameter Gy
// (diameter_server.cpp) and CAP gsmSCF (cap_server.cpp) call sites are left unchanged and stay
// deterministic-only, a real, disclosed scope choice: P4.8's own success metric (reduction in
// Nchf round-trips) is specifically about the HTTP Nchf_ConvergedCharging path, so only main.cpp's
// real Create/Update handlers pass the real pointers.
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
                 chf::AiQuotaSizer* ai_quota_sizer = nullptr,
                 chf::QuotaFeatureStore* quota_feature_store = nullptr,
                 std::optional<std::time_t> invocation_time_stamp = std::nullopt,
                 // ADR-0303: the request's own attributes, for offering scope matching. The
                 // default is empty, but no caller relies on it any more: N40 passes the TS 32.291
                 // request's own attributes, Gy passes every AVP the peer sent (ADR-0346) and CAP
                 // passes the InitialDP's own parameters (ADR-0351). A call site that passed
                 // nothing would silently match only unscoped offerings -- which is exactly the
                 // bug ADR-0351 found in the CAP path.
                 const nlohmann::json& attributes = nlohmann::json::object(),
                 // ADR-0446: forwarded to build_rating_grant unchanged. All three real call sites
                 // (main.cpp's Nchf Create/Update, diameter_server.cpp's Gy CCR-I/U,
                 // cap_server.cpp's InitialDP) pass the same CHF-wide snapshot -- the
                 // single-shared-code-path property this function already exists for means they
                 // could not reasonably each wire it differently.
                 chf::CatalogSnapshot* catalog_snapshot = nullptr,
                 // ADR-0848: rate and reserve exactly this many service units instead of the
                 // price's whole unitOfMeasure (one SMS out of a "100 SMS" price); 0 costs nothing.
                 std::optional<std::uint64_t> exact_service_units = std::nullopt,
                 // ADR-0950: the usage in the request is what came since the last report, not the
                 // session's running total.
                 bool used_is_interval = false,
                 // ADR-1067: false when this protocol reports use only at the end.
                 bool reports_use = true);

// ADR-0833: told of every change in what a subscriber has committed -- plus a reservation's cost,
// minus the unused part when the session ends -- for all protocols, because all of them charge
// through the two functions above. Set once, before the NF starts serving; it runs on the charging
// threads, so it must be quick and must not throw.
// `in_use` is the same without what sessions hold that have used nothing yet (ADR-1067).
using SpendingObserver = std::function<void(const std::string& supi, double amount, double in_use)>;
void set_spending_observer(SpendingObserver observer);

// ADR-1011: a charge was refused by `refuseIf` with a `message` for the customer. As above.
using RefusalObserver = std::function<void(
    const std::string& supi, const std::string& fact, const std::string& message)>;
void set_refusal_observer(RefusalObserver observer);

// A comma-separated list of base URLs.
std::vector<std::string> parse_peer_bases(const std::string& value);

// ADR-0850: rate every subscriber from the products they bought. Unset, the catalogue's first match
// is used for everyone. Set before the NF starts serving; `products` must outlive it.
void set_customer_products(CustomerProducts* products);

// P4.2/ADR-0055, TS 29.594 (Nchf_SpendingLimitControl): builds the real SpendingLimitStatus both
// Subscribe/Update return, per the real confirmed schema. Extracted from main.cpp (was anonymous-
// namespace-local) alongside the P4.5/ADR-0059 Stage 4 (Sy half) work, so diameter_server.cpp's
// real SLR/SLA handler can call the exact same function the HTTP Subscribe/Update handlers use --
// the same single-code-path property Stage 3/4's Gy/Rf work already established, applied to Sy.
//
// UPDATE (ADR-0072, gap-closure: real N28 end-to-end): `currentStatus` is no longer a hardcoded
// placeholder -- it's a real, per-policyCounterId lookup against `config_store` (this project's
// own real, disclosed operator/GUI-facing config surface, since TS29594's own spec text leaves the
// actual status values "not specified... out of scope of 3GPP", so this project must define its
// own real source for them rather than inventing per-call values). A policyCounterId with no
// configured status falls back to "unknown" -- the same least-invented placeholder as before, now
// only for the genuinely-unconfigured case rather than always.
sbi_gen::SpendingLimitStatus
build_spending_limit_status(const sbi_gen::SpendingLimitContext& context,
                            PolicyCounterConfigStore& config_store);

} // namespace chf
