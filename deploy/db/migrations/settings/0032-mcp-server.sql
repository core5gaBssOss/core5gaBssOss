-- ADR-1053: the settings of the functions, written by node-config alone. Made by
-- tools/nrm/settings_tables.py write from the console's schemas; do not edit.
CREATE SCHEMA mcp_server;
CREATE TABLE mcp_server.setting (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    node text NOT NULL UNIQUE REFERENCES common.node(node) ON DELETE CASCADE,
    node_config_base_url text,
    node_config_certs_dir text,
    comment text,
    pii_audit_database_url text NOT NULL,
    balance_management_base_url text,
    chf_base_url text,
    product_catalog_base_url text,
    nrf_base_url text,
    agents_set boolean NOT NULL DEFAULT false,
    rating_database_url text NOT NULL,
    cdr_host text NOT NULL,
    cdr_port bigint NOT NULL,
    cdr_user text NOT NULL,
    cdr_password text NOT NULL,
    cdr_database text NOT NULL
);
CREATE TABLE mcp_server.agents (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.setting(id) ON DELETE CASCADE,
    customer_agent_set boolean NOT NULL DEFAULT false,
    revenue_agent_set boolean NOT NULL DEFAULT false,
    ops_agent_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.customer_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    pinned_subject text,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.customer_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mcp_server.revenue_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.revenue_agent_tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.revenue_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
CREATE TABLE mcp_server.ops_agent (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.agents(id) ON DELETE CASCADE,
    comment text,
    tools_set boolean NOT NULL DEFAULT false,
    UNIQUE (parent_id)
);
CREATE TABLE mcp_server.ops_agent_tools (
    id bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    parent_id bigint NOT NULL REFERENCES mcp_server.ops_agent(id) ON DELETE CASCADE,
    position integer NOT NULL,
    value text NOT NULL,
    UNIQUE (parent_id, position)
);
