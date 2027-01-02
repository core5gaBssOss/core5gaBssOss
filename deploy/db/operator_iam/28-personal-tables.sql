-- ADR-1114: who sees the tables that say something about single persons, for example where a phone was. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('personal_data:read', 'personal_data', 'read', 'Read the tables with data of single persons, such as positions of phones')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('auditor', 'personal_data:read', 'GLOBAL')
ON CONFLICT DO NOTHING;
