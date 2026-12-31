-- ADR-1043: the back office opens, changes and closes purses, sees and sets what a price can depend on, and sees how a
-- charge came about. Repeatable.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('purse:manage', 'purse', 'manage', 'Open, read, change and close purses'),
 ('charging_fact:read', 'charging_fact', 'read', 'See what the network knows that a price depends on'),
 ('charging_fact:set', 'charging_fact', 'set', 'Set what a price depends on, for a customer, a slice or the network'),
 ('charge:read', 'charge', 'read', 'See how a charge came about')
ON CONFLICT (id) DO NOTHING;
INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES -- the customers of any shop
 ('back_office_agent', 'purse:manage', 'GLOBAL'),
 ('back_office_agent', 'charging_fact:read', 'GLOBAL'),
 ('back_office_agent', 'charging_fact:set', 'GLOBAL'),
 ('back_office_agent', 'charge:read', 'GLOBAL')
ON CONFLICT DO NOTHING;
