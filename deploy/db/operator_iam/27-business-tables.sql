-- ADR-1112: who sees and changes the business tables of the functions, for example the devices of the EIR. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('function_table:read', 'function_table', 'read', 'Read the business tables of the network functions'),
 ('function_table:change', 'function_table', 'change', 'Change the business tables of the network functions')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('network_config_engineer', 'function_table:read', 'GLOBAL'),
 ('network_config_engineer', 'function_table:change', 'GLOBAL'),
 ('network_config_approver', 'function_table:read', 'GLOBAL'),
 ('auditor', 'function_table:read', 'GLOBAL')
ON CONFLICT DO NOTHING;
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_database WHERE datname = 'functions') THEN
        GRANT CONNECT ON DATABASE functions TO oam_gui_bff; -- structure and figures, as in 23-database-view.sql
    END IF;
END $$;
