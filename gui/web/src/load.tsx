// ADR-1069: how hard the databases and the event bus work, which statements cost the most, and what would make it
// better. Figures and the shape of statements only: the values in them never reach the browser.
import { useEffect, useState } from 'react';

import { call } from './api';
import { LineChart, short, type Point } from './chart';
import { DatabaseAdministration, Grid, Name, number, problem, size } from './database';
import { nameOf } from './menus';

type Figures = Record<string, number>;
interface Improvement {
  level: 'high' | 'medium' | 'low';
  what: string;
  why: string;
  how: string;
  statement?: string;
}
interface Statement {
  text: string;
  login: string | null;
  calls: number;
  totalMs: number;
  meanMs: number;
  mostMs: number;
  rows: number;
  rowsRead?: number;
  fromMemoryPercent?: number | null;
  temporaryBytes?: number;
  memoryBytes?: number;
  sharePercent: number;
}
interface Load {
  kind: string;
  tables: Record<string, string | number | null>[];
  statements: { on: boolean; list: Statement[] };
  waits: { kind: string; event: string; sessions: number }[];
  blocked: { login: string; program: string; seconds: number; by: string }[];
  servers?: Record<string, string | number | boolean>[];
  history?: Figures[];
  improvements: Improvement[];
}
export interface Asked<T> {
  view: T | null;
  failed: string;
}
interface Tick {
  at: number;
  counters: Figures;
  now: Figures;
}

/** Asks for the figures every five seconds while the page is open and seen. */
export function usePulse(path: string): Asked<Tick[]> {
  const [ticks, setTicks] = useState<Tick[]>([]);
  const [failed, setFailed] = useState('');
  useEffect(() => {
    let wanted = true;
    setTicks([]);
    const ask = () => {
      if (document.hidden) return;
      void call('GET', `${path}/pulse`).then((r) => {
        if (!wanted) return;
        setFailed(r.ok ? '' : problem(r.body, r.status));
        if (r.ok) setTicks((t) => [...t, r.body as Tick].slice(-240));
      });
    };
    ask();
    const timer = setInterval(ask, 5000);
    return () => {
      wanted = false;
      clearInterval(timer);
    };
  }, [path]);
  return { view: ticks, failed };
}

export function useLoad(path: string, asked: number): Asked<Load> {
  const [state, setState] = useState<Asked<Load>>({ view: null, failed: '' });
  useEffect(() => {
    let wanted = true;
    void call('GET', `${path}/load`).then((r) => {
      if (wanted) setState({ view: r.ok ? (r.body as Load) : null, failed: r.ok ? '' : problem(r.body, r.status) });
    });
    return () => {
      wanted = false;
    };
  }, [path, asked]);
  return state;
}

/** How fast a counter grows in a second, between each two answers. After a restart it counts from 0. */
const rate = (ticks: Tick[], key: string): Point[] =>
  ticks.slice(1).flatMap((t, i) => {
    const passed = (t.at - ticks[i].at) / 1000;
    return passed <= 0 ? [] : [{ at: t.at, value: Math.max(0, (t.counters[key] - ticks[i].counters[key]) / passed) }];
  });
const level = (ticks: Tick[], key: string): Point[] => ticks.map((t) => ({ at: t.at, value: t.now[key] ?? 0 }));
const last = (p: Point[]) => p.at(-1)?.value;
const perSecond = (n: number | undefined, as = short) => (n === undefined ? '-' : as(n));
const ms = (n: unknown) => (typeof n !== 'number' ? '-' : n >= 10_000 ? `${short(n / 1000)} s` : `${n >= 10 ? Math.round(n) : n.toFixed(n < 1 ? 2 : 1)} ms`);

function Tile({ name, value, about, mark = '' }: { name: string; value: string; about: string; mark?: string }) {
  return (
    <div className={`tile ${mark}`}>
      <span>{name}</span>
      <strong>{value}</strong>
      <small>{about}</small>
    </div>
  );
}

function Panel({ title, points, unit, format, most }: { title: string; points: Point[]; unit?: string; format?: (n: number) => string; most?: number }) {
  return (
    <article className="panel">
      <h3>{title}</h3>
      <LineChart points={points} label={title} unit={unit} format={format} most={most} height={150} />
    </article>
  );
}

const Failed = ({ of }: { of: string }) => (of ? <p className="errors">{of}</p> : null);

export function Performance({ kind, pulse, load }: { kind: string; pulse: Asked<Tick[]>; load: Asked<Load> }) {
  const ticks = pulse.view ?? [];
  const now = ticks.at(-1)?.now;
  return (
    <>
      <Failed of={pulse.failed} />
      {now && kind === 'PostgreSQL' && <PostgresNow ticks={ticks} now={now} />}
      {now && kind === 'Doris' && <DorisNow now={now} ticks={ticks} history={load.view?.history ?? []} />}
      <Failed of={load.failed} />
      {load.view && (kind === 'Doris' ? <DorisParts load={load.view} /> : <PostgresParts load={load.view} />)}
    </>
  );
}

function PostgresNow({ ticks, now }: { ticks: Tick[]; now: Figures }) {
  const transactions = rate(ticks, 'transactions');
  const memory = ticks.slice(1).flatMap((t, i) => {
    const hit = t.counters.blocksFromMemory - ticks[i].counters.blocksFromMemory;
    const all = hit + t.counters.blocksFromDisk - ticks[i].counters.blocksFromDisk;
    return all > 0 ? [{ at: t.at, value: (100 * hit) / all }] : [];
  });
  const written: Point[] = rate(ticks, 'rowsAdded').map((p, i) => ({
    at: p.at,
    value: p.value + (rate(ticks, 'rowsChanged')[i]?.value ?? 0) + (rate(ticks, 'rowsDeleted')[i]?.value ?? 0),
  }));
  const used = now.connections / now.connectionsMost;
  return (
    <>
      <div className="tiles">
        <Tile name="Transactions" value={perSecond(last(transactions))} about="a second" />
        <Tile
          name="Connections"
          value={`${number(now.connections)} / ${number(now.connectionsMost)}`}
          about={`${number(now.active)} work now`}
          mark={used >= 0.8 ? 'attention' : ''}
        />
        <Tile name="From memory" value={memory.length ? `${last(memory)!.toFixed(1)} %` : '-'} about="of what is read" />
        <Tile name="Wait for a lock" value={number(now.waiting)} about="statements" mark={now.waiting > 0 ? 'attention' : ''} />
        <Tile
          name="Longest statement"
          value={`${short(now.longestStatementSeconds)} s`}
          about="of those that run"
          mark={now.longestStatementSeconds > 60 ? 'attention' : ''}
        />
        <Tile
          name="Longest transaction"
          value={`${short(now.longestTransactionSeconds)} s`}
          about={`${number(now.idleInTransaction)} are open and idle`}
          mark={now.longestTransactionSeconds > 900 ? 'attention' : ''}
        />
      </div>
      <div className="columns three">
        <Panel title="Transactions in a second" points={transactions} />
        <Panel title="Rows written in a second" points={written} />
        <Panel title="Rows read in a second" points={rate(ticks, 'rowsRead')} />
        <Panel title="Statements that run at a time" points={rate(ticks, 'busyMs').map((p) => ({ ...p, value: p.value / 1000 }))} />
        <Panel title="Read from memory" points={memory} format={(n) => `${n < 100 && n > 99 ? n.toFixed(1) : Math.round(n)} %`} most={100} />
        <Panel title="Log written in a second, whole server" points={rate(ticks, 'logBytes')} format={size} />
      </div>
    </>
  );
}

function DorisNow({ now, ticks, history }: { now: Figures; ticks: Tick[]; history: NonNullable<Load['history']> }) {
  const of = (key: string): Point[] => history.map((m) => ({ at: m.at, value: m[key] ?? 0 }));
  const m = history.at(-1);
  const old = 'No statement in the last hour, or the server keeps no record of them.';
  const chart = (title: string, key: string, format?: (n: number) => string) => (
    <article className="panel">
      <h3>{title}</h3>
      <LineChart points={of(key)} label={title} format={format} height={150} seconds={false} waiting={old} />
    </article>
  );
  return (
    <>
      <div className="tiles">
        <Tile name="Statements" value={m ? short(m.statements / 60) : '-'} about="a second, last full minute" />
        <Tile name="Answer time" value={m ? ms(m.slowMs) : '-'} about="95 of 100 are faster" />
        <Tile name="Running now" value={number(now.active)} about={`the longest for ${short(now.longestStatementSeconds ?? 0)} s`} />
        <Tile name="Processors" value={`${short(now.processorPercent)} %`} about="used by statements" mark={now.processorPercent > 80 ? 'attention' : ''} />
        <Tile name="Memory" value={size(now.memoryBytes)} about="used by statements" />
        <Tile name="New records" value={perSecond(last(rate(ticks, 'rowsAdded')))} about="a second, by the server's count" />
      </div>
      <div className="columns three">
        {chart('Statements in a minute', 'statements')}
        {chart('Answer time, 95 of 100 are faster', 'slowMs', ms)}
        {chart('Rows read in a minute', 'rowsRead')}
      </div>
    </>
  );
}

function PostgresParts({ load }: { load: Load }) {
  return (
    <>
      {load.blocked.length > 0 && (
        <>
          <h4>Who waits for whom</h4>
          <Grid heads={['Waits', 'Program', '#Since', 'For']}>
            {load.blocked.map((b, i) => (
              <tr key={i}>
                <td>{b.login}</td>
                <td>{b.program || '-'}</td>
                <td className="number">{short(b.seconds)} s</td>
                <td>{b.by}</td>
              </tr>
            ))}
          </Grid>
        </>
      )}
      {load.waits.length > 0 && (
        <>
          <h4>What the running statements wait for</h4>
          <Grid heads={['Kind', 'Event', '#Sessions']}>
            {load.waits.map((w) => (
              <tr key={w.event}>
                <td>{w.kind}</td>
                <td>{w.event}</td>
                <td className="number">{number(w.sessions)}</td>
              </tr>
            ))}
          </Grid>
        </>
      )}
      <h4>Busiest tables since the figures began</h4>
      <Grid heads={['Table', '#Rows', '#Size', '#Read by index', '#Read in full', '#Rows each time', '#Written', '#Changed in place', '#From memory']}>
        {load.tables.slice(0, 20).map((t) => (
          <tr key={String(t.name)}>
            <td>
              <Name of={String(t.name)} />
            </td>
            <td className="number">{number(t.rows)}</td>
            <td className="number">{size(t.bytes)}</td>
            <td className="number">{number(t.readByIndex)}</td>
            <td className="number">{number(t.fullReads)}</td>
            <td className="number">{Number(t.fullReads) > 0 ? number(Math.round(Number(t.rowsReadInFull) / Number(t.fullReads))) : '-'}</td>
            <td className="number">{number(t.written)}</td>
            <td className="number">{Number(t.changed) > 0 ? `${Math.round((100 * Number(t.changedInPlace)) / Number(t.changed))} %` : '-'}</td>
            <td className="number">{t.fromMemoryPercent === null ? '-' : `${t.fromMemoryPercent} %`}</td>
          </tr>
        ))}
      </Grid>
    </>
  );
}

function DorisParts({ load }: { load: Load }) {
  return (
    <>
      <h4>Servers</h4>
      <Grid heads={['Server', 'What it does', 'State', '#Processors', '#Data', '#Disk used', '#Disk free', '#Pieces of tables', '#Tasks now']}>
        {(load.servers ?? []).map((s, i) => (
          <tr key={i}>
            <td>{String(s.name)}</td>
            <td>{String(s.role)}</td>
            <td>
              <span className={`state ${s.alive ? 'running' : 'down'}`}>{s.alive ? 'Running' : 'Does not answer'}</span>
            </td>
            <td className="number">{number(s.processors)}</td>
            <td className="number">{s.data ?? '-'}</td>
            <td className="number">{typeof s.diskPercent === 'number' ? `${s.diskPercent} %` : '-'}</td>
            <td className="number">{s.free ?? '-'}</td>
            <td className="number">{number(s.pieces)}</td>
            <td className="number">{number(s.tasks)}</td>
          </tr>
        ))}
      </Grid>
      <h4>How the tables are cut</h4>
      <Grid heads={['Table', '#Rows', '#Size', '#Partitions', '#Pieces', '#Size of a piece', '#Versions not merged']}>
        {load.tables.map((t) => (
          <tr key={String(t.name)}>
            <td>
              <Name of={String(t.name)} />
            </td>
            <td className="number">{number(t.rows)}</td>
            <td className="number">{size(t.bytes)}</td>
            <td className="number">{number(t.partitions)}</td>
            <td className="number">{number(t.pieces)}</td>
            <td className="number">{Number(t.pieces) > 0 ? size(Number(t.bytes) / Number(t.pieces)) : '-'}</td>
            <td className="number">{number(t.versionsMost)}</td>
          </tr>
        ))}
      </Grid>
    </>
  );
}

const ORDERS: [keyof Statement, string][] = [
  ['totalMs', 'Time in all'],
  ['meanMs', 'Average time'],
  ['calls', 'Times run'],
  ['mostMs', 'Longest'],
];

export function Statements({ load }: { load: Asked<Load> }) {
  const [by, setBy] = useState<keyof Statement>('totalMs');
  const [search, setSearch] = useState('');
  if (!load.view) return load.failed ? <Failed of={load.failed} /> : <p>Loading...</p>;
  const { on, list } = load.view.statements;
  const doris = load.view.kind === 'Doris';
  if (!on) {
    return (
      <p className="empty">
        {doris
          ? 'The server keeps no record of its statements, or the login of the function may not read it.'
          : 'The server does not count its statements yet. Add pg_stat_statements to its shared_preload_libraries and restart it. The chapter on databases in the manual has the steps.'}
      </p>
    );
  }
  const shown = list
    .filter((s) => `${s.text} ${s.login}`.toLowerCase().includes(search.trim().toLowerCase()))
    .sort((a, b) => Number(b[by]) - Number(a[by]));
  return (
    <>
      <p className="note">
        {doris ? 'The last hour. ' : 'Since the count began. '}Statements that differ only in their values are one line. Each value is replaced by a
        question mark before it leaves the server.
      </p>
      <div className="toolbar">
        <input aria-label="Find a statement" placeholder="Find a statement" value={search} onChange={(e) => setSearch(e.target.value)} />
        <label>
          Order{' '}
          <select value={by} onChange={(e) => setBy(e.target.value as keyof Statement)}>
            {ORDERS.map(([k, l]) => (
              <option key={k} value={k}>
                {l}
              </option>
            ))}
          </select>
        </label>
      </div>
      <Grid heads={['Statement', '#Share of time', '#Times', '#Average', '#Longest', '#Rows', doris ? '#Rows read' : '#From memory', doris ? '#Memory' : '#Temporary']}>
        {shown.map((s, i) => (
          <tr key={i}>
            <td>
              <details className="statement">
                <summary>{s.text.slice(0, 110)}{s.text.length > 110 ? ' ...' : ''}</summary>
                <pre>{s.text}</pre>
              </details>
              <small className="note">{s.login ?? ''}</small>
            </td>
            <td className="number share">
              {s.sharePercent.toFixed(1)} %
              <span className="bar">
                <i style={{ width: `${Math.min(100, s.sharePercent)}%` }} />
              </span>
            </td>
            <td className="number">{number(s.calls)}</td>
            <td className="number">{ms(s.meanMs)}</td>
            <td className="number">{ms(s.mostMs)}</td>
            <td className="number">{number(s.rows)}</td>
            <td className="number">{doris ? number(s.rowsRead) : s.fromMemoryPercent == null ? '-' : `${s.fromMemoryPercent} %`}</td>
            <td className="number">{size(doris ? s.memoryBytes : s.temporaryBytes)}</td>
          </tr>
        ))}
      </Grid>
      {shown.length === 0 && <p className="empty">No statement fits.</p>}
    </>
  );
}

const LEVEL = { high: ['down', 'Now'], medium: ['attention', 'Soon'], low: ['never', 'When there is time'] } as const;

export function Improvements({ load }: { load: Asked<{ improvements: Improvement[] }> }) {
  if (!load.view) return load.failed ? <Failed of={load.failed} /> : <p>Loading...</p>;
  const list = load.view.improvements;
  return (
    <>
      <p className="note">
        Found by fixed rules from the figures of the server. The console proposes and changes nothing: a statement below is for the administrator of
        the database, and a change of the tables belongs into the next version of the schema.
      </p>
      {list.length === 0 && <p className="empty">Nothing to improve was found.</p>}
      {list.map((i, n) => (
        <article key={n} className="improvement">
          <span className={`state ${LEVEL[i.level][0]}`}>{LEVEL[i.level][1]}</span>
          <div>
            <strong>{i.what}</strong>
            <p>{i.why}</p>
            <p>{i.how}</p>
            {i.statement && <pre>{i.statement}</pre>}
          </div>
        </article>
      ))}
    </>
  );
}

interface Topic {
  name: string;
  own: boolean;
  partitions: number;
  copies: number;
  withoutLeader: number;
  copiesMissing: number;
  written: number;
  held: number;
  settings: Record<string, string>;
}
interface Group {
  name: string;
  state: string;
  readers: number;
  behind?: number;
  partitions?: number;
  topics?: { name: string; behind: number }[];
  members: { program: string; from: string }[];
}
interface Bus extends Tick {
  brokers: { id: number; name: string; controls: boolean; leads: number }[];
  topics: Topic[];
  groups: Group[];
  improvements: Improvement[];
}

const kept = (v: string | undefined) => {
  const t = Number(v);
  if (!v) return '-';
  if (t < 0) return 'for ever';
  return t >= 86_400_000 ? `${short(t / 86_400_000)} days` : `${short(t / 3_600_000)} hours`;
};

const PARTS = ['Performance', 'Topics', 'Readers', 'Brokers', 'Improvements'] as const;

export function EventBus({ node, setting }: { node: string; setting: string }) {
  const { view: ticks, failed } = usePulse(`/api/nodes/${node}/databases/${setting}`);
  const [tab, setTab] = useState<(typeof PARTS)[number]>('Performance');
  const all = (ticks ?? []) as Bus[];
  const bus = all.at(-1);
  const topicRate = (name: string) => {
    const before = all.at(-2);
    const old = before?.topics.find((t) => t.name === name);
    const now = bus?.topics.find((t) => t.name === name);
    return before && old && now && bus ? Math.max(0, ((now.written - old.written) * 1000) / (bus.at - before.at)) : undefined;
  };
  const written = rate(all, 'written');
  const read = rate(all, 'read');
  const missing = bus?.topics.reduce((n, t) => n + t.copiesMissing + t.withoutLeader, 0) ?? 0;
  const urgent = bus?.improvements.filter((i) => i.level !== 'low').length ?? 0;
  return (
    <section className="database" aria-label="Event bus">
      <h3>Event bus (Kafka)</h3>
      <Failed of={failed} />
      {!bus && !failed && <p>Loading...</p>}
      {bus && (
        <>
          <div className="toolbar">
            <span className="chips" role="tablist">
              {PARTS.map((t) => (
                <button key={t} role="tab" aria-selected={tab === t} className={tab === t ? 'primary' : ''} onClick={() => setTab(t)}>
                  {t}
                  {t === 'Improvements' && urgent > 0 && <b className="bad">{urgent}</b>}
                </button>
              ))}
            </span>
          </div>
          {tab === 'Performance' && (
            <>
              <div className="tiles">
                <Tile name="Written" value={perSecond(last(written))} about="messages a second" />
                <Tile name="Read" value={perSecond(last(read))} about="messages a second, all groups" />
                <Tile name="Waiting" value={number(bus.now.behind)} about="messages not read yet" mark={bus.now.behind > 10_000 ? 'attention' : ''} />
                <Tile name="Brokers" value={number(bus.brokers.length)} about="answer" />
                <Tile name="Missing copies" value={number(missing)} about="partitions" mark={missing > 0 ? 'down' : ''} />
                <Tile name="Answer time" value={ms(bus.now.answerMs)} about="connect and ask" />
              </div>
              <div className="columns three">
                <Panel title="Messages written in a second" points={written} />
                <Panel title="Messages read in a second" points={read} />
                <Panel title="Messages that wait for a reader" points={level(all, 'behind')} />
              </div>
            </>
          )}
          {tab === 'Topics' && (
            <Grid heads={['Topic', '#Partitions', '#Copies', '#Copies to confirm', '#Written', '#A second', '#Held', 'Kept', 'State']}>
              {bus.topics.map((t) => (
                <tr key={t.name}>
                  <td>
                    <strong>
                      <Name of={t.name} />
                    </strong>{' '}
                    {t.own && <span className="chip">this function</span>}
                  </td>
                  <td className="number">{number(t.partitions)}</td>
                  <td className="number">{number(t.copies)}</td>
                  <td className="number">{t.settings['min.insync.replicas'] ?? '-'}</td>
                  <td className="number">{number(t.written)}</td>
                  <td className="number">{perSecond(topicRate(t.name))}</td>
                  <td className="number">{number(t.held)}</td>
                  <td>{kept(t.settings['retention.ms'])}</td>
                  <td>
                    {t.withoutLeader + t.copiesMissing === 0 ? (
                      <span className="state running">Complete</span>
                    ) : (
                      <span className={`state ${t.withoutLeader ? 'down' : 'attention'}`}>
                        {t.withoutLeader ? `${t.withoutLeader} without a leader` : `${t.copiesMissing} miss a copy`}
                      </span>
                    )}
                  </td>
                </tr>
              ))}
            </Grid>
          )}
          {tab === 'Readers' &&
            (bus.groups.length === 0 ? (
              <p className="empty">No group reads from this event bus.</p>
            ) : (
              <Grid heads={['Group', 'State', '#Readers', '#Partitions', '#Waiting', 'Where', 'Programs']}>
                {bus.groups.map((g) => (
                  <tr key={g.name}>
                    <td>
                      <strong>
                        <Name of={g.name} />
                      </strong>
                    </td>
                    <td>{g.state}</td>
                    <td className="number">{number(g.readers)}</td>
                    <td className="number">{number(g.partitions)}</td>
                    <td className="number">{number(g.behind)}</td>
                    <td>{(g.topics ?? []).filter((t) => t.behind > 0).map((t) => `${t.name}: ${number(t.behind)}`).join(', ') || '-'}</td>
                    <td>{[...new Set(g.members.map((m) => `${m.program} ${m.from}`))].join(', ') || '-'}</td>
                  </tr>
                ))}
              </Grid>
            ))}
          {tab === 'Brokers' && (
            <Grid heads={['Broker', '#Number', '#Leads partitions', 'Role']}>
              {bus.brokers.map((b) => (
                <tr key={b.id}>
                  <td>{b.name}</td>
                  <td className="number">{b.id}</td>
                  <td className="number">{number(b.leads)}</td>
                  <td>{b.controls ? 'keeps the messages, controls the others' : 'keeps the messages'}</td>
                </tr>
              ))}
            </Grid>
          )}
          {tab === 'Improvements' && <Improvements load={{ view: bus, failed: '' }} />}
        </>
      )}
    </section>
  );
}

interface Store {
  node: string;
  setting: string;
  kind: string;
  host: string;
  port: number;
  name: string;
  user: string;
  usedBy: string[];
}
const ORDER = ['PostgreSQL', 'Doris', 'Kafka', 'Valkey'];
const KIND: Record<string, string> = {
  PostgreSQL: 'Customers, products, balances and settings',
  Doris: 'Charging records and analytics',
  Kafka: 'Event bus between functions',
  Valkey: 'State of the functions in memory',
};

/** Every database and event bus once, with the functions that use it. */
export function DatabasesScreen({ node, setting }: { node: string; setting: string }) {
  const [list, setList] = useState<Store[] | null>(null);
  const [failed, setFailed] = useState('');
  useEffect(() => {
    void call('GET', '/api/databases').then((r) => {
      setList(r.ok ? (r.body as { databases: Store[] }).databases : null);
      setFailed(r.ok ? '' : problem(r.body, r.status));
    });
  }, []);
  const open = list?.find((d) => d.node === node && d.setting === setting);
  const address = (d: Store) => (d.kind === 'Kafka' || d.host.includes(',') ? d.host : `${d.host}:${d.port}`);
  if (open) {
    return (
      <section className="one-database">
        <p>
          <a href="#/databases">All databases</a>
        </p>
        <h2>
          {open.kind} {open.name}
        </h2>
        <p className="note">
          {address(open)}. Used by {open.usedBy.map(nameOf).join(', ')}.
        </p>
        {open.kind === 'Kafka' ? (
          <EventBus node={node} setting={setting} />
        ) : (
          <DatabaseAdministration node={node} setting={setting} name={open.name} login={open.user} />
        )}
      </section>
    );
  }
  return (
    <section>
      <h2>Databases and event bus</h2>
      <p className="note">Open one to see its load, its slowest statements, its tables and what would make it better.</p>
      <Failed of={failed} />
      {!list && !failed && <p>Loading...</p>}
      {ORDER.filter((k) => list?.some((d) => d.kind === k)).map((k) => (
        <div key={k}>
          <h3>
            {k} <small className="note">{KIND[k]}</small>
          </h3>
          <Grid heads={[k === 'Kafka' ? 'Topic' : 'Database', 'Address', 'Used by', '']}>
            {list!
              .filter((d) => d.kind === k)
              .map((d) => (
                <tr key={`${d.node} ${d.setting}`}>
                  <td>
                    <strong>{d.name || '-'}</strong>
                  </td>
                  <td>
                    <Name of={address(d)} />
                  </td>
                  <td>{d.usedBy.map(nameOf).join(', ')}</td>
                  <td>{k !== 'Valkey' && <a href={`#/databases/${d.node}/${d.setting}`}>Open</a>}</td>
                </tr>
              ))}
          </Grid>
          {k === 'Valkey' && <p className="note">The console sees whether they answer (Databases of each function), not their load.</p>}
        </div>
      ))}
    </section>
  );
}
