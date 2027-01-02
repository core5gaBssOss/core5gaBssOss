-- ADR-1110: the back office looks at what one subscriber has in the UDR. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('subscriber_data:read', 'subscriber_data', 'read', 'Read what a subscriber may use in the network')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('back_office_agent', 'subscriber_data:read', 'GLOBAL')
ON CONFLICT DO NOTHING;
