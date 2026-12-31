-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA common;
CREATE TABLE common.node (
    node text PRIMARY KEY,
    component text NOT NULL,
    version bigint NOT NULL,
    changed_by text NOT NULL,
    changed_at_ms bigint NOT NULL,
    delivered_sha256 text NOT NULL -- of the sealed document in etcd that these rows are
);
-- The settings that an operator changed. Their values are in the tables of the function.
CREATE TABLE common.operator_change (
    node text NOT NULL REFERENCES common.node(node) ON DELETE CASCADE,
    path text NOT NULL, -- a JSON pointer
    PRIMARY KEY (node, path)
);
CREATE TABLE common.history (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL,
    version bigint NOT NULL,
    at timestamptz NOT NULL DEFAULT now(),
    changed_by text NOT NULL,
    reason text NOT NULL CHECK (reason IN ('operator', 'program')) -- program: a release brought other settings
);
CREATE INDEX history_node ON common.history (node, id);
CREATE TABLE common.history_change (
    history_id bigint NOT NULL REFERENCES common.history(id) ON DELETE CASCADE,
    path text NOT NULL,
    old_value text, -- JSON; NULL: the setting was not there. Sealed when it is a secret
    new_value text,
    PRIMARY KEY (history_id, path)
);
