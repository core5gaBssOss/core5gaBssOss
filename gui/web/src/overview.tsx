// The whole network on one screen (ADR-1022, ADR-1066): what runs, what needs a person, the traffic.
// It is what the functions report about themselves every ten seconds.
import { useEffect, useMemo, useRef, useState } from 'react';

import { call } from './api';
import { FUNCTIONS, GROUPS, nameOf, POINTS } from './menus';
import { ago, running, stateOf, stateText, why, type NodeRow, type Overview, type State } from './nodes';

export interface Sample {
  at: number;
  rate: number; // requests answered in a second
  refused: number;
  failed: number;
  byNode: Record<string, number>;
}
export interface Network {
  view: Overview | null;
  failed: boolean;
  samples: Sample[];
}
const KEPT = 180; // half an hour

/** Asks for the state every ten seconds, and works out the traffic between two reports of an instance. */
export function useNetwork(allowed: boolean): Network {
  const [network, setNetwork] = useState<Network>({ view: null, failed: false, samples: [] });
  const last = useRef(new Map<string, { seen: number; good: number; refused: number; failed: number; rate: [number, number, number] }>());
  useEffect(() => {
    if (!allowed) return;
    const load = () =>
      void call('GET', '/api/nodes').then((r) => {
        if (!r.ok) return setNetwork((n) => ({ ...n, failed: true }));
        const view = r.body as Overview;
        const sample: Sample = { at: Date.now(), rate: 0, refused: 0, failed: 0, byNode: {} };
        let measured = false;
        for (const node of view.nodes) {
          for (const i of running(node)) {
            if (!i.answers) continue;
            const key = `${node.node} ${i.instance}`;
            const now = { seen: i.seen, good: i.answers.good, refused: i.answers.clientErrors, failed: i.answers.serverErrors };
            const before = last.current.get(key);
            let rate: [number, number, number] = before?.rate ?? [0, 0, 0];
            if (before && now.seen > before.seen) {
              const per = (a: number, b: number) => Math.max(0, a - b) / ((now.seen - before.seen) / 1000); // after a restart it counts from 0
              rate = [per(now.good, before.good), per(now.refused, before.refused), per(now.failed, before.failed)];
            }
            if (before) measured = true;
            last.current.set(key, { ...now, rate });
            sample.rate += rate[0];
            sample.refused += rate[1];
            sample.failed += rate[2];
            sample.byNode[node.node] = (sample.byNode[node.node] ?? 0) + rate[0];
          }
        }
        setNetwork((n) => ({ view, failed: false, samples: measured ? [...n.samples, sample].slice(-KEPT) : n.samples }));
      });
    load();
    const timer = setInterval(load, 10_000);
    return () => clearInterval(timer);
  }, [allowed]);
  return network;
}

const short = (n: number) => (n >= 100 || n === 0 ? Math.round(n).toLocaleString('en') : n.toFixed(1));

/** A round number not below n. */
const top = (n: number) => {
  const p = 10 ** Math.floor(Math.log10(Math.max(n, 1)));
  return [1, 2, 5, 10].map((f) => f * p).find((x) => x >= n) ?? n;
};

function TrafficChart({ samples }: { samples: Sample[] }) {
  const box = useRef<HTMLDivElement>(null);
  const [width, setWidth] = useState(640);
  const [at, setAt] = useState<number | null>(null);
  useEffect(() => {
    if (!box.current) return;
    const watch = new ResizeObserver(([e]) => setWidth(Math.max(260, e.contentRect.width)));
    watch.observe(box.current);
    return () => watch.disconnect();
  }, []);
  const H = 200;
  const L = 46;
  const B = 22;
  const max = top(Math.max(...samples.map((s) => s.rate), 1));
  const t0 = samples[0]?.at ?? 0;
  const span = Math.max(1, (samples.at(-1)?.at ?? 1) - t0);
  const x = (s: Sample) => L + ((s.at - t0) / span) * (width - L - 12);
  const y = (v: number) => 10 + (1 - v / max) * (H - B - 10);
  const time = (ms: number) => new Date(ms).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' });
  if (samples.length < 2) {
    return (
      <div ref={box} className="chart empty">
        The traffic is measured from the moment you open this page. The first figures are here after about twenty seconds.
      </div>
    );
  }
  const line = samples.map((s, i) => `${i ? 'L' : 'M'}${x(s).toFixed(1)} ${y(s.rate).toFixed(1)}`).join('');
  const shown = at === null ? null : samples[at];
  const move = (clientX: number) => {
    const px = clientX - box.current!.getBoundingClientRect().left;
    setAt(samples.reduce((best, s, i) => (Math.abs(x(s) - px) < Math.abs(x(samples[best]) - px) ? i : best), 0));
  };
  return (
    <div ref={box} className="chart" onPointerMove={(e) => move(e.clientX)} onPointerLeave={() => setAt(null)}>
      <svg width={width} height={H} role="img" aria-label="Requests answered in a second">
        {[0, 0.5, 1].map((f) => (
          <g key={f}>
            <line className="grid" x1={L} x2={width - 12} y1={y(max * f)} y2={y(max * f)} />
            <text x={L - 8} y={y(max * f) + 4} textAnchor="end">
              {short(max * f)}
            </text>
          </g>
        ))}
        <text x={L} y={H - 4}>
          {time(t0)}
        </text>
        <text x={width - 12} y={H - 4} textAnchor="end">
          {time(samples.at(-1)!.at)}
        </text>
        <path className="area" d={`${line}L${x(samples.at(-1)!)} ${y(0)}L${x(samples[0])} ${y(0)}Z`} />
        <path className="line" d={line} />
        {shown && (
          <>
            <line className="cross" x1={x(shown)} x2={x(shown)} y1={10} y2={H - B} />
            <circle className="dot" cx={x(shown)} cy={y(shown.rate)} r={5} />
          </>
        )}
      </svg>
      {shown && (
        <div className="tooltip" style={{ left: Math.min(x(shown) + 10, width - 160), top: 8 }}>
          <strong>{short(shown.rate)} a second</strong>
          <span>{time(shown.at)}</span>
          <span>
            {short(shown.refused)} refused, {short(shown.failed)} failed
          </span>
        </div>
      )}
    </div>
  );
}

export function StateMark({ state }: { state: State }) {
  return <span className={`state ${state}`}>{stateText[state]}</span>;
}

function Banner({ network }: { network: Network }) {
  const { view, failed } = network;
  if (!view || (view.central && view.answers && !failed)) return null;
  return (
    <p className="banner" role="alert">
      {!view.central
        ? 'This console has no node-config service, so it knows the functions but not their state.'
        : 'The node-config service does not answer. The functions go on running; this picture may be old.'}
    </p>
  );
}

const STATES: State[] = ['running', 'attention', 'down', 'never'];

export function OverviewScreen({ network }: { network: Network }) {
  const { view, failed, samples } = network;
  const nodes = useMemo(() => view?.nodes ?? [], [view]);
  if (!view) return <p>{failed ? 'The state of the network is not available.' : 'Loading...'}</p>;
  const count = (s: State, of = nodes) => of.filter((n) => stateOf(n) === s).length;
  const databases = nodes.flatMap((n) => running(n).flatMap((i) => i.databases ?? []));
  const attention = nodes.filter((n) => why(n).length > 0 || stateOf(n) === 'down');
  const now = samples.at(-1);
  const busy = Object.entries(now?.byNode ?? {})
    .filter(([, rate]) => rate > 0)
    .sort((a, b) => b[1] - a[1])
    .slice(0, 8);
  return (
    <section>
      <h2>Network overview</h2>
      <Banner network={network} />
      <div className="tiles">
        {STATES.map((s) => (
          <a key={s} className={`tile ${s}`} href={`#/functions/${s}`}>
            <span>{stateText[s]}</span>
            <strong>{count(s)}</strong>
            <small>of {nodes.length} functions</small>
          </a>
        ))}
        <a className="tile" href="#/functions">
          <span>Databases</span>
          <strong>
            {databases.filter((d) => d.answers).length} / {databases.length}
          </strong>
          <small>connections answer</small>
        </a>
        <div className="tile">
          <span>Requests</span>
          <strong>{now ? short(now.rate) : '-'}</strong>
          <small>{now ? `answered a second, ${short(now.failed)} failed` : 'answered a second'}</small>
        </div>
      </div>
      <div className="columns">
        <article className="panel wide">
          <h3>Requests answered in a second, all functions</h3>
          <TrafficChart samples={samples} />
        </article>
        <article className="panel">
          <h3>Busiest functions now</h3>
          {busy.length === 0 ? (
            <p className="empty">No traffic measured yet.</p>
          ) : (
            <ul className="bars">
              {busy.map(([id, rate]) => (
                <li key={id} title={`${nameOf(id)}: ${short(rate)} requests a second`}>
                  <a href={`#/nf/${id}`}>{nameOf(id)}</a>
                  <span className="bar">
                    <i style={{ width: `${(rate / busy[0][1]) * 100}%` }} />
                  </span>
                  <span className="number">{short(rate)}</span>
                </li>
              ))}
            </ul>
          )}
        </article>
        <article className="panel">
          <h3>Areas</h3>
          <table>
            <tbody>
              {GROUPS.map((g) => {
                const of = nodes.filter((n) => n.group === g);
                const bad = count('down', of) + count('attention', of);
                return of.length === 0 ? null : (
                  <tr key={g}>
                    <td>
                      <a href={`#/functions/${encodeURIComponent(g)}`}>{g}</a>
                    </td>
                    <td className="number">
                      {count('running', of)} of {of.length}
                    </td>
                    <td>{bad > 0 ? <span className="state attention">{bad} to check</span> : null}</td>
                  </tr>
                );
              })}
            </tbody>
          </table>
        </article>
        <article className="panel wide">
          <h3>Needs a person</h3>
          {attention.length === 0 ? (
            <p className="empty">Nothing. Every function that was started runs, and its databases answer.</p>
          ) : (
            <table>
              <tbody>
                {attention.map((n) => (
                  <tr key={n.node}>
                    <td>
                      <a href={`#/nf/${n.node}`}>{nameOf(n.node)}</a>
                    </td>
                    <td>
                      <StateMark state={stateOf(n)} />
                    </td>
                    <td>{why(n).join(' ')}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          )}
        </article>
      </div>
    </section>
  );
}

/** Every function as a card. Each one opens its own page. */
export function FunctionsScreen({ network, only, visible }: { network: Network; only: string; visible: (id: string) => boolean }) {
  const [search, setSearch] = useState('');
  const rows = new Map((network.view?.nodes ?? []).map((n) => [n.node, n]));
  const all: { id: string; title: string; group: string; row?: NodeRow }[] = FUNCTIONS.filter((f) => visible(f.id)).map((f) => ({
    id: f.id,
    title: f.title,
    group: f.group,
    row: rows.get(f.id),
  }));
  for (const n of rows.values()) if (!all.some((f) => f.id === n.node)) all.push({ id: n.node, title: n.title, group: n.group || 'Other', row: n });
  const shown = all.filter(
    (f) =>
      (only === '' || f.group === only || (f.row && stateOf(f.row) === only)) &&
      `${f.id} ${nameOf(f.id)} ${f.title}`.toLowerCase().includes(search.trim().toLowerCase()),
  );
  const states = only === '' || STATES.includes(only as State);
  return (
    <section>
      <h2>{only === '' ? 'All network functions' : states ? `Functions: ${stateText[only as State]}` : only}</h2>
      <Banner network={network} />
      <div className="toolbar">
        <input aria-label="Find a function" placeholder="Find a function" value={search} onChange={(e) => setSearch(e.target.value)} />
        {states && (
          <span className="chips">
            {(['', ...STATES] as const).map((s) => (
              <a key={s} href={`#/functions${s ? `/${s}` : ''}`} className={only === s ? 'chip active' : 'chip'}>
                {s ? stateText[s] : 'All'} {s ? all.filter((f) => f.row && stateOf(f.row) === s).length : all.length}
              </a>
            ))}
          </span>
        )}
      </div>
      {GROUPS.filter((g) => shown.some((f) => f.group === g)).map((g) => (
        <div key={g}>
          <h3>{g}</h3>
          <div className="cards">
            {shown
              .filter((f) => f.group === g)
              .map(({ id, title, row }) => (
                <a key={id} className={`card ${row ? stateOf(row) : 'never'}`} href={`#/nf/${id}`}>
                  <strong>{nameOf(id)}</strong>
                  <span>{title}</span>
                  <small>
                    {row && <StateMark state={stateOf(row)} />}
                    {row && running(row).length > 0 && (
                      <span>
                        {running(row).length} instance{running(row).length > 1 ? 's' : ''}, up {ago(Math.max(...running(row).map((i) => i.started)))}
                      </span>
                    )}
                  </small>
                </a>
              ))}
          </div>
        </div>
      ))}
      {shown.length === 0 && <p className="empty">No function fits.</p>}
    </section>
  );
}

export function PointsScreen() {
  const [search, setSearch] = useState('');
  const shown = POINTS.filter((p) => `${p.id} ${p.between} ${p.protocol} ${p.spec}`.toLowerCase().includes(search.trim().toLowerCase()));
  return (
    <section>
      <h2>Reference points</h2>
      <p className="note">
        Each interface of the network with the settings of both sides. A setting opens on the page of its function.
      </p>
      <div className="toolbar">
        <input aria-label="Find a reference point" placeholder="N4, PFCP, AMF ..." value={search} onChange={(e) => setSearch(e.target.value)} />
        <span className="note">
          {shown.length} of {POINTS.length}
        </span>
      </div>
      <PointTable points={shown} />
    </section>
  );
}

export function PointTable({ points, of }: { points: typeof POINTS; of?: string }) {
  return (
    <div className="scroll">
      <table>
        <thead>
          <tr>
            <th>Point</th>
            <th>Between</th>
            <th>Protocol or service</th>
            <th>Specification</th>
            <th>Settings</th>
          </tr>
        </thead>
        <tbody>
          {points.map((p) => (
            <tr key={p.id}>
              <td>
                <strong>{p.id}</strong>
              </td>
              <td>{p.between}</td>
              <td>
                {p.protocol}
                {p.note ? <small className="note">{p.note}</small> : null}
              </td>
              <td>{p.spec}</td>
              <td>
                {Object.entries(p.settings ?? {})
                  .filter(([nf]) => !of || nf === of)
                  .map(([nf, keys]) => (
                    <div key={nf} className="links">
                      {!of && <span>{nameOf(nf)}:</span>}
                      {keys.map((k) => (
                        <a key={k} href={`#/nf/${nf}/find/${k}`}>
                          {k}
                        </a>
                      ))}
                    </div>
                  ))}
              </td>
            </tr>
          ))}
        </tbody>
      </table>
    </div>
  );
}
