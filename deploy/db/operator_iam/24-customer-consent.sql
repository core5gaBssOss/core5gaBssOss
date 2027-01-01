-- ADR-1065: the back office records what a customer agrees to. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('customer_consent:manage', 'customer_consent', 'manage', 'Read and record what a customer agrees to')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('back_office_agent', 'customer_consent:manage', 'GLOBAL')
ON CONFLICT DO NOTHING;
