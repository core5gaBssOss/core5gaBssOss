// The nodes (ADR-1022): what runs and what does not, each node's databases, restarts. The picture is
// what the nodes report about themselves every ten seconds; the BFF hides what I may not see.

import { useCallback, useEffect, useMemo, useState } from 'react';

import { call, type ApiResult } from './api';

interface Instance {
  instance: string;
  host: string;
  running: boolean;
  started: number;
  seen: number;
  version?: number;
  fromEnvironment?: string[];
  live?: string[]; // settings that need no restart (ADR-1029)
  waiting?: string[]; // changed settings that do
  refused?: Record<string, string>;
  answers?: { good: number; clientErrors: number; serverErrors: number };
  databases?: { setting: string; answers: boolean; ms: number }[];
}
interface NodeRow {
  node: string;
  title: string;
  group: string;
  version: number | null; // null: it has never started
  changedBy?: string;
  changedAt?: number;
  restartAsked?: boolean;
  instances: Instance[];
}
interface Overview {
  central: boolean;
  answers: boolean;
  nodes: NodeRow[];
}
interface Database {
  setting: string;
  kind: string;
  host: string;
  port: number;
  name: string;
  user: string;
}

type State = 'running' | 'attention' | 'down' | 'never';
const stateText: Record<State, string> = {
  running: 'Running',
  attention: 'Needs attention',
  down: 'Down',
  never: 'Not started',
};
const running = (n: NodeRow) => n.instances.filter((i) => i.running);
const needsRestart = (n: NodeRow) => running(n).some((i) => (i.waiting ?? []).length > 0);
const oldSettings = (n: NodeRow) => running(n).some((i) => i.version !== undefined && i.version !== n.version);
const lostDatabases = (n: NodeRow) => running(n).flatMap((i) => (i.databases ?? []).filter((d) => !d.answers));

export function stateOf(n: NodeRow): State {
  if (n.version === null) return 'never';
  if (running(n).length === 0) return 'down';
  return n.instances.length > running(n).length || lostDatabases(n).length > 0 ? 'attention' : 'running';
}
const why = (n: NodeRow): string[] => {
  const lost = n.instances.length - running(n).length;
  const out = [];
  if (n.version !== null && n.instances.length === 0) out.push('It was stopped in order.');
  if (lost > 0) out.push(`${lost} instance(s) no longer report.`);
  for (const d of new Set(lostDatabases(n).map((x) => x.setting))) out.push(`The database of ${d} does not answer.`);
  const waiting = [...new Set(running(n).flatMap((i) => i.waiting ?? []))];
  if (waiting.length > 0) out.push(`These changed settings take effect with a restart: ${waiting.join(', ')}.`);
  else if (oldSettings(n)) out.push('The settings were changed. The node takes them within ten seconds.');
  const refused = new Map(running(n).flatMap((i) => Object.entries(i.refused ?? {})));
  for (const [setting, reason] of refused) out.push(`The node refused ${setting} (${reason}) and runs with the value before. Correct it: a restart is not possible until then.`);
  if (n.restartAsked) out.push('A restart is under way.');
  return out;
};
const ago = (ms: number) => {
  const s = Math.max(0, Math.round((Date.now() - ms) / 1000));
  if (s < 90) return `${s} s`;
  if (s < 5400) return `${Math.round(s / 60)} min`;
  return s < 172800 ? `${Math.round(s / 3600)} h` : `${Math.round(s / 86400)} days`;
};
const total = (n: NodeRow, key: 'good' | 'clientErrors' | 'serverErrors') =>
  running(n).reduce((sum, i) => sum + (i.answers?.[key] ?? 0), 0);

export function NodesScreen({ can }: { can: (permission: string) => boolean }) {
  const [view, setView] = useState<Overview | null>(null);
  const [failed, setFailed] = useState(false);
  const [filter, setFilter] = useState<State | 'all'>('all');
  const [search, setSearch] = useState('');
  const [open, setOpen] = useState<string | null>(null);
  const load = useCallback(
    () =>
      void call('GET', '/api/nodes').then((r) => {
        setFailed(!r.ok);
        if (r.ok) setView(r.body as Overview);
      }),
    [],
  );
  useEffect(() => {
    load();
    const timer = setInterval(load, 10_000);
    return () => clearInterval(timer);
  }, [load]);
  const nodes = useMemo(() => view?.nodes ?? [], [view]);
  const count = (s: State) => nodes.filter((n) => stateOf(n) === s).length;
  const databases = nodes.flatMap((n) => running(n).flatMap((i) => i.databases ?? []));
  const shown = nodes.filter(
    (n) =>
      (filter === 'all' || stateOf(n) === filter) &&
      `${n.node} ${n.title}`.toLowerCase().includes(search.trim().toLowerCase()),
  );
  const groups = [...new Set(shown.map((n) => n.group))].sort(
    (a, b) => Number(b === 'Core network') - Number(a === 'Core network') || a.localeCompare(b),
  );
  const selected = nodes.find((n) => n.node === open);
  if (!view) return <p>{failed ? 'The state of the nodes is not available.' : 'Loading...'}</p>;
  return (
    <section>
      <h2>Nodes</h2>
      {(!view.central || !view.answers || failed) && (
        <p className="banner" role="alert">
          {!view.central
            ? 'This console has no node-config service, so it knows the nodes but not their state.'
            : 'The node-config service does not answer. The nodes go on running; this picture may be old.'}
        </p>
      )}
      <div className="tiles">
        {(['running', 'attention', 'down', 'never'] as State[]).map((s) => (
          <button key={s} className={`tile ${s}`} aria-pressed={filter === s} onClick={() => setFilter(filter === s ? 'all' : s)}>
            <strong>{count(s)}</strong> {stateText[s]}
          </button>
        ))}
        <div className="tile">
          <strong>
            {databases.filter((d) => d.answers).length} / {databases.length}
          </strong>{' '}
          Database connections answer
        </div>
      </div>
      <label className="search">
        Find a node <input value={search} onChange={(e) => setSearch(e.target.value)} />
      </label>
      {selected && <NodeDetail node={selected} can={can} onClose={() => setOpen(null)} />}
      {groups.map((g) => (
        <div key={g}>
          <h3>{g}</h3>
          <div className="cards">
            {shown
              .filter((n) => n.group === g)
              .map((n) => (
                <button key={n.node} className={`card ${stateOf(n)}`} aria-expanded={open === n.node} onClick={() => setOpen(n.node)}>
                  <strong>{n.node}</strong>
                  <span className={`state ${stateOf(n)}`}>{stateText[stateOf(n)]}</span>
                  <span className="note">{n.title}</span>
                  {running(n).length > 0 && (
                    <span className="note">
                      {running(n).length} instance{running(n).length > 1 ? 's' : ''}, up {ago(Math.max(...running(n).map((i) => i.started)))}
                    </span>
                  )}
                  {needsRestart(n) && <span className="note">Restart needed</span>}
                </button>
              ))}
          </div>
        </div>
      ))}
      {shown.length === 0 && <p>No node fits.</p>}
    </section>
  );
}

function NodeDetail({ node, can, onClose }: { node: NodeRow; can: (permission: string) => boolean; onClose: () => void }) {
  const li = node.node.startsWith('li-') ? 'li' : 'nf';
  const [reason, setReason] = useState('');
  const [answer, setAnswer] = useState<ApiResult | null>(null);
  useEffect(() => setAnswer(null), [node.node]);
  const live = [...new Set(running(node).flatMap((i) => i.live ?? []))].sort();
  const environment = [...new Set(node.instances.flatMap((i) => i.fromEnvironment ?? []))];
  return (
    <article className="approval" aria-label={`Node ${node.node}`}>
      <header className="top">
        <h3>
          {node.node} <span className={`state ${stateOf(node)}`}>{stateText[stateOf(node)]}</span>
        </h3>
        <button onClick={onClose}>Close</button>
      </header>
      <p>{node.title}</p>
      {why(node).map((w) => (
        <p key={w}>{w}</p>
      ))}
      {node.instances.length > 0 && (
        <table>
          <thead>
            <tr>
              <th>Instance</th>
              <th>State</th>
              <th>Up</th>
              <th>Settings</th>
              <th>Requests answered</th>
              <th>Refused (4xx)</th>
              <th>Failed (5xx)</th>
            </tr>
          </thead>
          <tbody>
            {node.instances.map((i) => (
              <tr key={i.instance}>
                <td>{i.instance}</td>
                <td>{i.running ? 'Running' : `Silent for ${ago(i.seen)}`}</td>
                <td>{ago(i.started)}</td>
                <td>version {i.version ?? '?'}</td>
                <td>{i.answers?.good ?? '-'}</td>
                <td>{i.answers?.clientErrors ?? '-'}</td>
                <td>{i.answers?.serverErrors ?? '-'}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      {running(node).length > 1 && (
        <p className="note">
          Together: {total(node, 'good')} answered, {total(node, 'clientErrors')} refused, {total(node, 'serverErrors')} failed.
        </p>
      )}
      {(node.version ?? 0) > 0 && node.changedAt ? (
        <p className="note">
          Settings last changed by {node.changedBy} on {new Date(node.changedAt).toLocaleString()}.
        </p>
      ) : null}
      {live.length > 0 && <p className="note">These settings take effect without a restart: {live.join(', ')}.</p>}
      {environment.length > 0 && (
        <p className="note">Set by the environment of the program, so a change here has no effect: {environment.join(', ')}.</p>
      )}
      {can(`${li}_config:read`) && <Databases node={node} canChange={can(`${li}_config:change`)} />}
      {can(`${li}_config:read`) && <History node={node} />}
      {can(`${li}_restart:request`) && running(node).length > 0 && (
        <>
          <h4>Restart</h4>
          <p className="note">
            A second person approves it. The instances stop one after the other, and each is started by what supervises it
            (Compose, Kubernetes).
          </p>
          <label>
            Reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          </label>{' '}
          <button
            disabled={reason.trim() === ''}
            onClick={() => void call('POST', `/api/nodes/${node.node}/restart`, { reason }).then(setAnswer)}
          >
            Ask for a restart
          </button>
          <Sent r={answer} />
        </>
      )}
    </article>
  );
}

function Sent({ r }: { r: ApiResult | null }) {
  if (!r) return null;
  const body = r.body as { detail?: string; validationErrors?: string[] } | null;
  return r.ok ? (
    <p role="status">Sent. It waits for a second person under Approvals.</p>
  ) : (
    <p role="alert" className="errors">
      Not sent: {body?.validationErrors?.join('; ') ?? body?.detail ?? `HTTP ${r.status}`}
    </p>
  );
}

interface Entry {
  version: number;
  at: number;
  by: string;
  reason: string;
  changes: { path: string[]; old?: { value?: unknown; secret?: boolean }; new?: { value?: unknown; secret?: boolean } }[];
}

function History({ node }: { node: NodeRow }) {
  const [list, setList] = useState<Entry[] | null>(null);
  useEffect(() => {
    setList(null);
    void call('GET', `/api/nodes/${node.node}/history`).then((r) =>
      setList(r.ok ? ((r.body as { history?: Entry[] } | null)?.history ?? []) : null),
    );
  }, [node.node, node.version]);
  if (!list) return null; // a function whose settings are not in tables yet
  const shown = (v?: { value?: unknown; secret?: boolean }) =>
    v === undefined ? 'not set' : v.secret ? 'secret' : typeof v.value === 'string' ? v.value : JSON.stringify(v.value);
  return (
    <>
      <h4>History of the settings</h4>
      <table>
        <thead>
          <tr>
            <th>When</th>
            <th>Version</th>
            <th>Who</th>
            <th>Setting</th>
            <th>Before</th>
            <th>After</th>
          </tr>
        </thead>
        <tbody>
          {list.flatMap((e) =>
            (e.changes.length > 0 ? e.changes : [null]).map((c, i) => (
              <tr key={`${e.at}-${e.version}-${i}`}>
                <td>{new Date(e.at).toLocaleString()}</td>
                <td>{e.version}</td>
                <td>{e.reason === 'operator' ? e.by : 'the program at its start'}</td>
                <td>{c ? c.path.join(' › ') : 'all settings'}</td>
                <td>{c ? shown(c.old) : ''}</td>
                <td>{c ? shown(c.new) : ''}</td>
              </tr>
            )),
          )}
        </tbody>
      </table>
    </>
  );
}

function Databases({ node, canChange }: { node: NodeRow; canChange: boolean }) {
  const [list, setList] = useState<Database[] | null>(null);
  const [editable, setEditable] = useState(false);
  const [edit, setEdit] = useState<(Database & { password: string }) | null>(null);
  const [reason, setReason] = useState('');
  const [answer, setAnswer] = useState<ApiResult | null>(null);
  useEffect(() => {
    setEdit(null);
    setAnswer(null);
    setList(null);
    void call('GET', `/api/nodes/${node.node}/databases`).then((r) => {
      const b = r.body as { databases?: Database[]; editable?: boolean } | null;
      setList(r.ok ? (b?.databases ?? []) : null);
      setEditable(r.ok && b?.editable === true);
    });
  }, [node.node, node.version]);
  const reports = (setting: string) => running(node).flatMap((i) => (i.databases ?? []).filter((d) => d.setting === setting));
  const reach = (setting: string) => {
    const all = reports(setting);
    const good = all.filter((d) => d.answers);
    if (all.length === 0) return 'Not known';
    if (good.length < all.length) return `Does not answer ${all.length - good.length} of ${all.length} instance(s)`;
    return `Answers in ${Math.max(...good.map((d) => d.ms)).toFixed(1)} ms`;
  };
  const send = () => {
    if (!edit) return;
    const { setting, host, port, name, user, password } = edit;
    const change: Record<string, unknown> = { host, port, name };
    if (edit.kind !== 'Valkey') change.user = user;
    if (password !== '') change.password = password;
    void call('POST', `/api/nodes/${node.node}/databases`, { setting, change, reason }).then((r) => {
      setAnswer(r);
      if (r.ok) setEdit(null);
    });
  };
  return (
    <>
      <h4>Databases</h4>
      {list?.length === 0 && <p>This node has no database.</p>}
      {list && list.length > 0 && (
        <table>
          <thead>
            <tr>
              <th>Kind</th>
              <th>Address</th>
              <th>Database</th>
              <th>User</th>
              <th>Seen from the node</th>
              <th />
            </tr>
          </thead>
          <tbody>
            {list.map((d) => (
              <tr key={d.setting}>
                <td title={d.setting}>{d.kind}</td>
                <td>
                  {d.host.includes(',') ? d.host : `${d.host}:${d.port}`}
                </td>
                <td>{d.name}</td>
                <td>{d.user || '-'}</td>
                <td>{reach(d.setting)}</td>
                <td>{editable && canChange && <button onClick={() => setEdit({ ...d, password: '' })}>Change</button>}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
      {edit && (
        <fieldset className="object-control">
          <legend>
            {edit.kind} ({edit.setting})
          </legend>
          <label className="control">
            Address <input value={edit.host} onChange={(e) => setEdit({ ...edit, host: e.target.value })} />
          </label>
          <label className="control">
            Port <input type="number" value={edit.port} onChange={(e) => setEdit({ ...edit, port: Number(e.target.value) })} />
          </label>
          <label className="control">
            Database <input value={edit.name} onChange={(e) => setEdit({ ...edit, name: e.target.value })} />
          </label>
          {edit.kind !== 'Valkey' && (
            <>
              <label className="control">
                User <input value={edit.user} onChange={(e) => setEdit({ ...edit, user: e.target.value })} />
              </label>
              <label className="control">
                New password (empty: it stays)
                <input
                  className="secret"
                  autoComplete="off"
                  value={edit.password}
                  onChange={(e) => setEdit({ ...edit, password: e.target.value })}
                />
              </label>
            </>
          )}
          <label className="control">
            Reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          </label>
          <p className="note">The data does not move: the other database must have it. It takes effect with a restart.</p>
          <button disabled={reason.trim() === ''} onClick={send}>
            Send for approval
          </button>
          <button onClick={() => setEdit(null)}>Cancel</button>
        </fieldset>
      )}
      <Sent r={answer} />
    </>
  );
}
