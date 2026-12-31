-- ADR-1022: the dashboard of all nodes, restarts with a second person, and the lawful-interception
-- nodes, which the operators of the network do not see (TS 33.127). Repeatable: a new database runs it
-- from the init script, an existing one through scripts/db/migrate.py.
INSERT INTO iam.permission(id, resource, action, description) VALUES
 ('node_status:read',          'node_status',        'read',    'See the state of every node'),
 ('nf_restart:request',        'nf_restart',         'request', 'Propose the restart of a node (four-eyes)'),
 ('li_config:read',            'li_config',          'read',    'See the lawful-interception nodes and their configuration (credentials masked)'),
 ('li_config:change',          'li_config',          'change',  'Propose a configuration change of a lawful-interception node (four-eyes)'),
 ('li_restart:request',        'li_restart',         'request', 'Propose the restart of a lawful-interception node (four-eyes)'),
 ('li_config_approval:decide', 'li_config_approval', 'decide',  'Approve or reject changes and restarts of the lawful-interception nodes')
ON CONFLICT DO NOTHING;

INSERT INTO iam.role(id, name, description, privileged) VALUES
 ('li_config_engineer', 'Lawful-interception engineer', 'Proposes changes of the lawful-interception nodes', true),
 ('li_config_approver', 'Lawful-interception approver', 'Checker for changes of the lawful-interception nodes', true)
ON CONFLICT DO NOTHING;

INSERT INTO iam.role_permission(role_id, permission_id, scope) VALUES
 ('network_config_engineer', 'node_status:read', 'GLOBAL'),
 ('network_config_engineer', 'nf_restart:request', 'GLOBAL'),
 ('network_config_approver', 'node_status:read', 'GLOBAL'),
 ('auditor', 'node_status:read', 'GLOBAL'),
 ('li_config_engineer', 'node_status:read', 'GLOBAL'),
 ('li_config_engineer', 'li_config:read', 'GLOBAL'),
 ('li_config_engineer', 'li_config:change', 'GLOBAL'),
 ('li_config_engineer', 'li_restart:request', 'GLOBAL'),
 ('li_config_approver', 'node_status:read', 'GLOBAL'),
 ('li_config_approver', 'li_config:read', 'GLOBAL'),
 ('li_config_approver', 'li_config_approval:decide', 'GLOBAL')
ON CONFLICT DO NOTHING;

INSERT INTO iam.sod_rule(id, permission_a, permission_b, description) VALUES
 ('sod-restart', 'nf_restart:request', 'config_approval:decide', 'Restart maker cannot be a config checker'),
 ('sod-li-config', 'li_config:change', 'li_config_approval:decide', 'LI maker cannot be an LI checker'),
 ('sod-li-restart', 'li_restart:request', 'li_config_approval:decide', 'LI restart maker cannot be an LI checker')
ON CONFLICT DO NOTHING;

INSERT INTO iam.approval_policy(permission_id, threshold_amount, threshold_currency, approver_permission)
SELECT p.permission_id, NULL, NULL, p.approver
FROM (VALUES ('nf_restart:request', 'config_approval:decide'),
             ('li_config:change', 'li_config_approval:decide'),
             ('li_restart:request', 'li_config_approval:decide')) AS p(permission_id, approver)
WHERE NOT EXISTS (SELECT 1 FROM iam.approval_policy a WHERE a.permission_id = p.permission_id);
