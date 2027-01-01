// ADR-1068: a database as its administrator sees it: its tables with their columns, keys, indexes and sizes, the
// server, the sessions and the settings. It shows how the data is kept, never the data.
import { Fragment, useEffect, useState, type ReactNode } from 'react';

import { call } from './api';
import { Improvements, Performance, Statements, useLoad, usePulse } from './load';

interface Table {
  schema: string;
  name: string;
  about?: string | null;
  partitions?: number;
  rows: number | null;
  bytes: number | null;
  indexBytes: number | null;
  columns: number;
  deadRows?: number;
  fullScans?: number;
  indexScans?: number;
  inserted?: number;
  updated?: number;
  deleted?: number;
  vacuumed?: string | null;
  analyzed?: string | null;
  rights?: string[];
}
interface Column {
  name: string;
  type: string;
  required: boolean;
  default: string | null;
  about: string | null;
  key: boolean;
}
interface Setting {
  name: string;
  value: string | null;
  unit?: string | null;
  default?: string | null;
  category: string;
  about?: string;
  from?: string;
  takesEffect?: string;
  waitsForRestart?: boolean;
}
type Row = Record<string, unknown>;
interface View {
  kind: string;
  server: Row & { standbys?: Row[] };
  tables: Table[];
  settings: Setting[];
  sessions: Row[];
}
interface Detail {
  about?: string | null;
  columns: Column[];
  indexes: { name: string; definition: string; unique: boolean; valid: boolean; bytes: number; used: number }[];
  rules: { name: string; kind: string; definition: string }[];
  partitions: { name: string; holds: string | null; rows: number | null; bytes: number | null }[];
}

export const number = (n: unknown) => (typeof n === 'number' ? n.toLocaleString('en') : '-');
export const size = (n: unknown): string => {
  if (typeof n !== 'number') return '-';
  const units = ['B', 'kB', 'MB', 'GB', 'TB'];
  let i = 0;
  let v = n;
  while (v >= 1024 && i < units.length - 1) {
    v /= 1024;
    i += 1;
  }
  return `${i === 0 || v >= 100 ? Math.round(v) : v.toFixed(1)} ${units[i]}`;
};
export const when = (t: unknown) => (typeof t === 'string' ? new Date(t).toLocaleString() : '-');
export const problem = (body: unknown, status: number) => String((body as { detail?: string } | null)?.detail ?? `HTTP ${status}`);

/** A technical name that may go to the next line after an underscore or a dot, and nowhere else. */
export const Name = ({ of }: { of: string }) => (
  <>
    {of.split(/(?<=[_.])/).map((part, i) => (
      <Fragment key={i}>
        {i > 0 && <wbr />}
        {part}
      </Fragment>
    ))}
  </>
);

export function Grid({ heads, children }: { heads: string[]; children: ReactNode }) {
  return (
    <div className="scroll">
      <table>
        <thead>
          <tr>
            {heads.map((h, i) => (
              <th key={i} className={h.startsWith('#') ? 'number' : undefined}>
                {h.replace('#', '')}
              </th>
            ))}
          </tr>
        </thead>
        <tbody>{children}</tbody>
      </table>
    </div>
  );
}

const TABS = ['Performance', 'Statements', 'Improvements', 'Tables', 'Sessions', 'Server', 'Server settings'] as const;

export function DatabaseAdministration({ node, setting, name, login }: { node: string; setting: string; name: string; login: string }) {
  const [view, setView] = useState<View | null>(null);
  const [failed, setFailed] = useState('');
  const [tab, setTab] = useState<(typeof TABS)[number]>('Performance');
  const [asked, setAsked] = useState(0);
  const path = `/api/nodes/${node}/databases/${setting}`;
  useEffect(() => {
    let wanted = true;
    setFailed('');
    void call('GET', path).then((r) => {
      if (!wanted) return;
      setView(r.ok ? (r.body as View) : null);
      setFailed(r.ok ? '' : problem(r.body, r.status));
    });
    return () => {
      wanted = false;
    };
  }, [path, asked]);
  const pulse = usePulse(path);
  const load = useLoad(path, asked);
  const urgent = load.view?.improvements.filter((i) => i.level !== 'low').length ?? 0;
  return (
    <section className="database" aria-label={`Database ${name}`}>
      <h3>Database {name}</h3>
      {failed && <p className="errors">{failed}</p>}
      {!view && !failed && <p>Loading...</p>}
      {view && (
        <>
          <div className="toolbar">
            <span className="chips" role="tablist">
              {TABS.filter((t) => t !== 'Sessions' || view.sessions.length > 0).map((t) => (
                <button key={t} role="tab" aria-selected={tab === t} className={tab === t ? 'primary' : ''} onClick={() => setTab(t)}>
                  {t}
                  {t === 'Improvements' && urgent > 0 && <b className="bad">{urgent}</b>}
                </button>
              ))}
            </span>
            <button onClick={() => setAsked((n) => n + 1)}>Refresh</button>
          </div>
          {tab === 'Performance' && <Performance kind={view.kind} pulse={pulse} load={load} />}
          {tab === 'Statements' && <Statements load={load} />}
          {tab === 'Improvements' && <Improvements load={load} />}
          {tab === 'Tables' && <Tables view={view} path={path} login={login} />}
          {tab === 'Server' && <Server view={view} />}
          {tab === 'Sessions' && <Sessions rows={view.sessions} />}
          {tab === 'Server settings' && <Settings list={view.settings} />}
        </>
      )}
    </section>
  );
}

function Tables({ view, path, login }: { view: View; path: string; login: string }) {
  const own = view.tables.filter((t) => (t.rights ?? ['SELECT']).length > 0);
  const [every, setEvery] = useState(own.length === 0);
  const [search, setSearch] = useState('');
  const [open, setOpen] = useState('');
  const all = every ? view.tables : own;
  const shown = all.filter((t) => `${t.schema}.${t.name} ${t.about ?? ''}`.toLowerCase().includes(search.trim().toLowerCase()));
  const sum = (key: 'rows' | 'bytes' | 'indexBytes') => all.reduce((n, t) => n + (t[key] ?? 0), 0);
  const postgres = view.kind === 'PostgreSQL';
  return (
    <>
      <p className="note">
        {all.length} tables, about {number(sum('rows'))} rows, {size(sum('bytes'))} of data and {size(sum('indexBytes'))} of indexes. The rows are
        an estimate of the server. This page shows how data is kept, never the data itself.
      </p>
      <div className="toolbar">
        <input aria-label="Find a table" placeholder="Find a table" value={search} onChange={(e) => setSearch(e.target.value)} />
        {own.length < view.tables.length && (
          <label>
            <input type="checkbox" checked={every} onChange={(e) => setEvery(e.target.checked)} /> also those that {login || 'this function'} may
            not read
          </label>
        )}
      </div>
      <Grid heads={['Table', '#Columns', '#Rows', '#Data', '#Indexes', ...(postgres ? ['#Dead rows', 'Rights of the function', 'Last vacuum'] : []), '']}>
        {shown.map((t) => {
          const id = postgres ? `${t.schema}.${t.name}` : t.name;
          return (
            <Fragment key={id}>
              <tr>
                <td>
                  <strong><Name of={id} /></strong>
                  {t.partitions ? <small className="note">{t.partitions} partitions</small> : null}
                  {t.about ? <small className="note">{t.about}</small> : null}
                </td>
                <td className="number">{number(t.columns)}</td>
                <td className="number">{number(t.rows)}</td>
                <td className="number">{size(t.bytes)}</td>
                <td className="number">{size(t.indexBytes)}</td>
                {postgres && (
                  <>
                    <td className="number">{number(t.deadRows)}</td>
                    <td>{(t.rights ?? []).map((r) => r.toLowerCase()).join(', ') || 'none'}</td>
                    <td>{when(t.vacuumed)}</td>
                  </>
                )}
                <td>
                  <button aria-expanded={open === id} aria-label={`${open === id ? 'Close' : 'Open'} table ${id}`} onClick={() => setOpen(open === id ? '' : id)}>
                    {open === id ? 'Close' : 'Open'}
                  </button>
                </td>
              </tr>
              {open === id && (
                <tr>
                  <td colSpan={9}>
                    <TableDetail path={`${path}/tables/${encodeURIComponent(id)}`} table={t} postgres={postgres} />
                  </td>
                </tr>
              )}
            </Fragment>
          );
        })}
      </Grid>
      {shown.length === 0 && <p className="empty">No table fits.</p>}
    </>
  );
}

function TableDetail({ path, table, postgres }: { path: string; table: Table; postgres: boolean }) {
  const [detail, setDetail] = useState<Detail | null>(null);
  const [failed, setFailed] = useState('');
  useEffect(() => {
    let wanted = true;
    void call('GET', path).then((r) => {
      if (!wanted) return;
      setDetail(r.ok ? (r.body as Detail) : null);
      setFailed(r.ok ? '' : problem(r.body, r.status));
    });
    return () => {
      wanted = false;
    };
  }, [path]);
  if (failed) return <p className="errors">{failed}</p>;
  if (!detail) return <p>Loading...</p>;
  const explained = detail.columns.some((c) => c.about);
  return (
    <div className="table-detail">
      <h4>Columns</h4>
      <Grid heads={['Name', 'Type', 'Required', 'Default', ...(explained ? ['What it is'] : [])]}>
        {detail.columns.map((c) => (
          <tr key={c.name}>
            <td>
              <Name of={c.name} /> {c.key && <span className="chip">key</span>}
            </td>
            <td>{c.type}</td>
            <td>{c.required ? 'yes' : 'no'}</td>
            <td>{c.default ?? ''}</td>
            {explained && <td>{c.about ?? ''}</td>}
          </tr>
        ))}
      </Grid>
      {detail.rules.length > 0 && (
        <>
          <h4>Keys and rules</h4>
          <Grid heads={['Name', 'Kind', 'Rule']}>
            {detail.rules.map((r) => (
              <tr key={r.name}>
                <td><Name of={r.name} /></td>
                <td>{r.kind}</td>
                <td>{r.definition}</td>
              </tr>
            ))}
          </Grid>
        </>
      )}
      {detail.indexes.length > 0 && (
        <>
          <h4>Indexes</h4>
          <Grid heads={['Name', 'Definition', '#Size', '#Times used']}>
            {detail.indexes.map((i) => (
              <tr key={i.name}>
                <td>
                  <Name of={i.name} /> {i.unique && <span className="chip">unique</span>} {!i.valid && <span className="state attention">not valid</span>}
                </td>
                <td>{i.definition}</td>
                <td className="number">{size(i.bytes)}</td>
                <td className="number">{number(i.used)}</td>
              </tr>
            ))}
          </Grid>
        </>
      )}
      {detail.partitions.length > 0 && (
        <>
          <h4>Partitions</h4>
          <Grid heads={['Name', 'Holds', '#Rows', '#Size']}>
            {detail.partitions.map((p) => (
              <tr key={p.name}>
                <td><Name of={p.name} /></td>
                <td>{p.holds ?? ''}</td>
                <td className="number">{number(p.rows)}</td>
                <td className="number">{size(p.bytes)}</td>
              </tr>
            ))}
          </Grid>
        </>
      )}
      {postgres && !table.partitions && (
        <p className="note">
          Since the figures of the server began: {number(table.inserted)} rows added, {number(table.updated)} changed, {number(table.deleted)} deleted;
          read through an index {number(table.indexScans)} times, and from one end to the other {number(table.fullScans)} times. Last analysed:{' '}
          {when(table.analyzed)}.
        </p>
      )}
    </div>
  );
}

function Server({ view }: { view: View }) {
  const s = view.server;
  const facts: [string, string][] = [
    ['Version', `${view.kind} ${String(s.version ?? '')}`],
    ['Size of this database', size(s.bytes)],
    ...(view.kind === 'PostgreSQL'
      ? ([
          ['Role', s.leads ? 'it leads, and takes the writes' : 'standby'],
          ['Started', when(s.started)],
          ['Connections', `${number(s.connections)} of at most ${number(s.connectionsMost)}, for all databases of the server`],
          ['Read from memory', s.fromMemoryPercent === null ? '-' : `${String(s.fromMemoryPercent)} %`],
          ['Transactions', `${number(s.committed)} completed, ${number(s.rolledBack)} rolled back`],
          ['Deadlocks', number(s.deadlocks)],
          ['Written to temporary files', size(s.temporaryBytes)],
        ] as [string, string][])
      : []),
  ];
  return (
    <>
      <table>
        <tbody>
          {facts.map(([k, v]) => (
            <tr key={k}>
              <th>{k}</th>
              <td>{v}</td>
            </tr>
          ))}
        </tbody>
      </table>
      {s.standbys && (
        <>
          <h4>Servers that copy it</h4>
          {s.standbys.length === 0 ? (
            <p className="empty">None.</p>
          ) : (
            <Grid heads={['Server', 'State', 'Copy', '#Behind by']}>
              {s.standbys.map((b) => (
                <tr key={String(b.name)}>
                  <td>{String(b.name)}</td>
                  <td>{String(b.state)}</td>
                  <td>{String(b.sync)}</td>
                  <td className="number">{number(b.behindMs)} ms</td>
                </tr>
              ))}
            </Grid>
          )}
        </>
      )}
    </>
  );
}

function Sessions({ rows }: { rows: Row[] }) {
  return (
    <Grid heads={['Login', 'Program', 'From', 'State', 'Since', 'Waits for', '#Blocked by']}>
      {rows.map((r, i) => (
        <tr key={i}>
          <td>{String(r.login ?? '-')}</td>
          <td>{String(r.program || '-')}</td>
          <td>{String(r.from ?? 'the server itself')}</td>
          <td>{String(r.state ?? '-')}</td>
          <td>{when(r.since)}</td>
          <td>{r.state === 'active' ? String(r.waitsFor ?? '-') : '-'}</td>
          <td className="number">{r.blockedBy ? `${number(r.blockedBy)} sessions` : '-'}</td>
        </tr>
      ))}
    </Grid>
  );
}

function Settings({ list }: { list: Setting[] }) {
  const [search, setSearch] = useState('');
  const [changed, setChanged] = useState(true);
  const own = (s: Setting) => s.default !== undefined && s.value !== s.default;
  const shown = list.filter(
    (s) => (!changed || search.trim() !== '' || own(s)) && `${s.name} ${s.about ?? ''} ${s.category}`.toLowerCase().includes(search.trim().toLowerCase()),
  );
  return (
    <>
      <p className="note">
        The settings belong to the server, so they hold for each database on it. They are set where the server is installed, not here.
      </p>
      <div className="toolbar">
        <input aria-label="Find a setting" placeholder="Find a setting" value={search} onChange={(e) => setSearch(e.target.value)} />
        <label>
          <input type="checkbox" checked={changed} onChange={(e) => setChanged(e.target.checked)} /> only those that differ from the default
        </label>
        <span className="note">
          {shown.length} of {list.length}
        </span>
      </div>
      <Grid heads={['Setting', 'Value', 'Default', 'Takes effect', 'What it does']}>
        {shown.map((s) => (
          <tr key={s.name}>
            <td>
              <strong><Name of={s.name} /></strong>
              <small className="note">{s.category}</small>
            </td>
            <td>
              {s.value} {s.unit ?? ''}
              {s.waitsForRestart && <small className="errors">changed, waits for a restart</small>}
            </td>
            <td>{s.default ?? ''}</td>
            <td>{{ restart: 'after a restart', never: 'fixed' }[s.takesEffect ?? ''] ?? s.takesEffect ?? ''}</td>
            <td>{s.about ?? ''}</td>
          </tr>
        ))}
      </Grid>
    </>
  );
}
