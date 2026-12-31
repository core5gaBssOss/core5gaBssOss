-- ADR-0987: the back office sets the limits of a company. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('company_limit:manage', 'company_limit', 'manage', 'Read and set the limits of a company''s departments and employees')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('back_office_agent', 'company_limit:manage', 'GLOBAL') -- a company is not a customer of one shop
ON CONFLICT DO NOTHING;
