-- ADR-1112: the business tables of the functions. node-config owns them and writes what operators
-- change; a function has a login of its own and sees its own tables only.
CREATE SCHEMA common;
-- Goes up with each change of a table. A function looks at it to know that it must read again.
CREATE TABLE common.table_version (
    function text NOT NULL,
    table_name text NOT NULL,
    version bigint NOT NULL DEFAULT 0,
    PRIMARY KEY (function, table_name)
);
-- Who changed which row, and what it was before.
CREATE TABLE common.row_change (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    function text NOT NULL,
    table_name text NOT NULL,
    row_key jsonb NOT NULL,
    row_before jsonb,
    row_after jsonb,
    changed_by text NOT NULL,
    reason text NOT NULL,
    changed_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX row_change_of_table ON common.row_change (function, table_name, id DESC);
