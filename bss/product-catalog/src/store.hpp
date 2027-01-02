#pragma once

#include <optional>
#include <pqxx/pqxx>
#include <stdexcept>
#include <string>
#include <vector>

#include "bss_sid/product.hpp"
#include "nf_config/pg_pool.hpp"

// Private to bss/product-catalog. Real PostgreSQL persistence (libpqxx) -- replaces this file's
// earlier in-memory-only std::unordered_map stores, per the user's explicit direction ("make sure
// proper top rated high speed DBs... is used for Data model and persistency") and
// docs/DATA_MODEL.md's E2 / docs/DECISIONS.md ADR-0053/ADR-0054 persistence decision: PostgreSQL,
// header fields as real columns, TMF620's array/nested fields as `jsonb` columns on the same row
// (see schema.sql). Disclosed, real limitation: one libpqxx `pqxx::connection` per store instance,
// serialized behind a mutex (libpqxx connections are not safe for concurrent use from multiple
// threads without external synchronization) -- same "one shared handle, one mutex" discipline this
// project already applied to sbi_core::http2::Client (ADR-0051), not a connection pool. A real
// connection pool is future work if/when this becomes a throughput bottleneck; not assumed to be
// one yet, since nothing has been benchmarked (ADR-0049's own standing disclosure).

namespace product_catalog {

// ADR-0384: the stores write the normalized TMF620 model in the consolidated charging DB
// (schema product_catalog, deploy/db/charging/30-product.sql + 31-product-lossless.sql). The
// relational model enforces what the JSONB model accepted silently, so two failure kinds are
// surfaced to the API instead of becoming a 500:
//   InvalidRequest -> 400: a missing mandatory field, a malformed date-time, a reference to an
//                          entity that does not exist (FK), a duplicate reference in one list.
//   Conflict       -> 409: deleting an entity something else still references (an offering in a
//                          customer's product_subscription, a price an offering uses, ...).
class InvalidRequest : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
class Conflict : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class ProductOfferingStore {
public:
    // resource_url is the collection's own real TMF620 URL (e.g.
    // "https://host:port/tmf-api/productCatalogManagement/v4/productOffering"), used to build each
    // stored resource's real `href` -- a genuine TMF620 field, not this project's invention.
    // conninfo is a libpq connection string (e.g. "postgresql://user:pass@host:port/dbname"); the
    // caller owns sourcing it (see main.cpp -- PRODUCT_CATALOG_DATABASE_URL env var, never
    // hardcoded credentials).
    ProductOfferingStore(std::string resource_url,
                         const std::string& conninfo,
                         std::size_t pool_size);

    // Server always assigns a fresh id/href on create, overwriting any client-supplied value --
    // matching real REST resource-creation semantics (the server owns identity assignment for a
    // POST to a collection). Returns the assigned id.
    std::string create(bss_sid::ProductOffering offering);
    std::optional<bss_sid::ProductOffering> get(const std::string& id);
    std::vector<bss_sid::ProductOffering> list();
    // ADR-1043: name, description, version, lifecycleStatus, statusReason and isSellable, as RFC
    // 7396 merges them; anything else in `patch` is an InvalidRequest. std::nullopt: no such
    // offering.
    std::optional<bss_sid::ProductOffering> patch(const std::string& id,
                                                  const nlohmann::json& patch);
    bool remove(const std::string& id);

    // ADR-0450: real observability for ADR-0449's pool hardening.
    std::size_t pool_in_use() const { return pool_.in_use(); }
    std::uint64_t pool_exhaustion_count() const { return pool_.exhaustion_count(); }

private:
    std::string resource_url_;
    nf_config::PgPool pool_;
};

class ProductOfferingPriceStore {
public:
    ProductOfferingPriceStore(std::string resource_url,
                              const std::string& conninfo,
                              std::size_t pool_size);

    std::string create(bss_sid::ProductOfferingPrice price);
    std::optional<bss_sid::ProductOfferingPrice> get(const std::string& id);
    std::vector<bss_sid::ProductOfferingPrice> list();
    bool remove(const std::string& id);

    // ADR-0450: real observability for ADR-0449's pool hardening.
    std::size_t pool_in_use() const { return pool_.in_use(); }
    std::uint64_t pool_exhaustion_count() const { return pool_.exhaustion_count(); }

private:
    std::string resource_url_;
    nf_config::PgPool pool_;
};

// New resource, added alongside the two above per docs/DATA_MODEL.md's E2 / the already-approved
// TMF620 extension scope: ProductSpecification -- what a ProductOffering.productSpecification
// references for its underlying definition, including configurable characteristics
// (productSpecCharacteristic / prodSpecCharValueUse -- see product.hpp's own header comment).
class ProductSpecificationStore {
public:
    ProductSpecificationStore(std::string resource_url,
                              const std::string& conninfo,
                              std::size_t pool_size);

    std::string create(bss_sid::ProductSpecification spec);
    std::optional<bss_sid::ProductSpecification> get(const std::string& id);
    std::vector<bss_sid::ProductSpecification> list();
    bool remove(const std::string& id);

    // ADR-0450: real observability for ADR-0449's pool hardening.
    std::size_t pool_in_use() const { return pool_.in_use(); }
    std::uint64_t pool_exhaustion_count() const { return pool_.exhaustion_count(); }

private:
    std::string resource_url_;
    nf_config::PgPool pool_;
};

} // namespace product_catalog
