-- ADR-1075: which version of the product is installed, for the operator screens. scripts/db/migrate.py adds a row at an
-- installation, an upgrade and a return to an older version, from deploy/db/product.json. Repeatable.
CREATE TABLE IF NOT EXISTS iam.product_version (
    id BIGINT GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    version TEXT NOT NULL,
    state TEXT NOT NULL CHECK (state IN ('released', 'in development')),
    installed_at TIMESTAMPTZ NOT NULL DEFAULT now()
);
COMMENT ON TABLE iam.product_version IS 'The versions installed here; the newest row is the one that runs';
GRANT SELECT ON iam.product_version TO oam_gui_bff;
