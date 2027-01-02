-- ADR-1100: packages that end together are renewed without reading whole tables.

-- The shares of a product, when it ends: characteristics->>'includedOf'.
CREATE INDEX IF NOT EXISTS idx_prodsub_included_of ON subscriber_mgmt.product_subscription
    ((characteristics ->> 'includedOf')) WHERE status = 'active';

-- Products that end: to be renewed or closed.
CREATE INDEX IF NOT EXISTS idx_prodsub_ending ON subscriber_mgmt.product_subscription (end_date)
    WHERE status = 'active' AND characteristics ? 'oneTimePrice';

-- Renewals that the network did not hear of yet (ADR-1072).
CREATE INDEX IF NOT EXISTS idx_prodsub_to_tell ON subscriber_mgmt.product_subscription (start_date)
    WHERE status = 'active' AND characteristics ? 'networkToTell';

-- The included amounts of a purchase: their ID is 'inc-<purchase>-<name>', and this is its first
-- part. bss/balance-management/src/order_balances.cpp asks with the same words.
CREATE INDEX IF NOT EXISTS idx_bucket_purchase ON balance_mgmt.bucket
    (left(id, length(id) - length(name) - 1)) WHERE id LIKE 'inc-%';
