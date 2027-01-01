// The page of one network function (ADR-1066): its state, all of its settings by topic, its interfaces, the
// products that depend on it, its databases, its history and its restart. Every function has one.
// What may be read and changed is decided by the BFF; hiding a menu entry is only a convenience.
import { useCallback, useEffect, useMemo, useState } from 'react';

import { call, type ApiResult } from './api';
import { NeighbourDiagram } from './diagram';
import { SchemaForm } from './forms/SchemaForm';
import { FunctionName } from './forms/told';
import {
  dependsOn,
  FUNCTIONS,
  handlesEvery,
  isLi,
  nameOf,
  pointsOf,
  PRICE_PARAMETERS,
  schemaFor,
  servicesOf,
  TEMPLATES,
  topicsOf,
  type FunctionInfo,
  type Template,
} from './menus';
import { Databases, History, Instances, Restart, running, stateOf, why, type NodeRow, type State } from './nodes';
import { PointTable, StateMark } from './overview';
import { useParameters } from './parameters';
import { ProductView } from './products';

type Obj = Record<string, unknown>;

interface ConfigView {
  nf: string;
  editable: boolean;
  started: boolean;
  apply: string;
  content: Obj;
  versions: { version: number; createdBy: string; createdAt: string; appliedAt: string; comment: string }[];
}

// What was changed and not sent stays while I look at other pages. It is gone when the page is closed.
const drafts = new Map<string, { base: string; data: Obj }>();
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);
const say = (v: unknown) => {
  const text = v === undefined ? 'not set' : typeof v === 'string' ? v : JSON.stringify(v);
  return text.length > 120 ? `${text.slice(0, 117)}...` : text;
};

function Answer({ r }: { r: ApiResult | null }) {
  if (!r) return null;
  const body = (r.body ?? {}) as { detail?: string; title?: string; validationErrors?: string[] };
  return (
    <div className={r.ok ? 'result ok' : 'result err'} role={r.ok ? 'status' : 'alert'}>
      <strong>{r.ok ? 'Sent. A second person decides under Approvals.' : `${r.status === 0 ? '' : 'Not sent: '}${body.detail ?? body.title ?? `HTTP ${r.status}`}`}</strong>
      {body.validationErrors && (
        <ul>
          {body.validationErrors.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
    </div>
  );
}

export function FunctionScreen(props: {
  id: string;
  part: string;
  topic: string;
  node?: NodeRow;
  states: Map<string, State>;
  can: (permission: string) => boolean;
  onNewProduct: (product: Obj) => void;
}) {
  const { id, part, topic, node, states, can, onNewProduct } = props;
  const about: FunctionInfo | undefined = FUNCTIONS.find((f) => f.id === id);
  const li = isLi(id) ? 'li' : 'nf';
  const mayRead = can(`${li}_config:read`);
  const mayChange = can(`${li}_config:change`);
  const mayRestart = can(`${li}_restart:request`);
  const mayProducts = can('product_offering:read') && can('product_offering_price:read');
  const [view, setView] = useState<ConfigView | null>(null);
  const [refused, setRefused] = useState<ApiResult | null>(null);
  const [data, setData] = useState<Obj>({});
  const [form, setForm] = useState(0); // a new form when the settings come from elsewhere than from it
  const [reason, setReason] = useState('');
  const [answer, setAnswer] = useState<ApiResult | null>(null);

  const load = useCallback(() => {
    if (!about || !mayRead) return;
    void call('GET', `/api/config/${id}`).then((r) => {
      setRefused(r.ok ? null : r);
      const v = r.ok ? (r.body as ConfigView) : null;
      setView(v);
      const kept = drafts.get(id);
      setData(v ? (kept && kept.base === JSON.stringify(v.content) ? kept.data : v.content) : {});
      setForm((n) => n + 1);
    });
  }, [id, about, mayRead]);
  useEffect(() => {
    setView(null);
    setAnswer(null);
    setReason('');
    load();
  }, [load]);

  const topics = useMemo(() => (about ? topicsOf(about.schema) : []), [about]);
  const points = useMemo(() => pointsOf(id), [id]);
  const properties = (about?.schema.properties ?? {}) as Record<string, unknown>;
  const changed = view ? [...new Set([...Object.keys(view.content), ...Object.keys(data)])].filter((k) => !same(view.content[k], data[k])) : [];
  const editable = Boolean(view?.editable && mayChange);

  const change = (next: Obj) => {
    setData(next);
    if (!view) return;
    if (Object.keys({ ...view.content, ...next }).every((k) => same(view.content[k], next[k]))) drafts.delete(id);
    else drafts.set(id, { base: JSON.stringify(view.content), data: next });
  };
  const discard = () => {
    drafts.delete(id);
    if (view) setData(view.content);
    setForm((n) => n + 1);
    setAnswer(null);
  };
  const send = () =>
    void call('POST', `/api/config/${id}`, { content: data, reason }).then((r) => {
      setAnswer(r);
      if (r.ok) {
        discard();
        setAnswer(r);
        setReason('');
      }
    });

  if (!about && !node) return <p>There is no function with the name {id}.</p>;

  // A link to one setting opens the topic that has it.
  const [where, wanted] =
    part === 'find'
      ? topic === PRICE_PARAMETERS
        ? ['parameters', '']
        : ['settings', topics.find((t) => t.keys.includes(topic))?.id ?? '']
      : [part || 'status', topic];
  const chosen = topics.find((t) => t.id === wanted) ?? topics[0];
  const link = (to: string) => `#/nf/${id}/${to}`;
  const entry = (to: string, label: string, active: boolean, count?: number) => (
    <a key={to} href={link(to)} className={active ? 'active' : ''} aria-current={active ? 'page' : undefined}>
      {label}
      {count ? <b title={`${count} changed and not sent`}>{count}</b> : null}
    </a>
  );
  const changedIn = (keys: string[]) => changed.filter((k) => keys.includes(k)).length;
  const settingsForm = (keys: string[]) =>
    view && about ? (
      <>
        {!editable && (
          <p className="note">
            {view.started === false
              ? 'This function has never started. These are the settings it is shipped with; they can be changed once it has started.'
              : 'You can read these settings, not change them.'}
          </p>
        )}
        <FunctionName.Provider value={id === 'nwdaf-mtlf' ? 'nwdaf' : id}>
          <SettingsForm key={`${form} ${keys.join()}`} about={about} keys={keys} data={data} readonly={!editable} onChange={change} />
        </FunctionName.Provider>
      </>
    ) : refused ? (
      <p className="errors">The settings are not available: {String((refused.body as Obj | null)?.detail ?? `HTTP ${refused.status}`)}</p>
    ) : (
      <p>Loading...</p>
    );

  return (
    <section className="function">
      <header className="heading">
        <div>
          <small>
            <a href={`#/functions/${encodeURIComponent(about?.group ?? node?.group ?? 'Other')}`}>{about?.group ?? node?.group}</a>
          </small>
          <h2>{nameOf(id)}</h2>
          <p className="full-name">
            <strong>{about?.full}</strong>
            {about?.spec && <span className="chip">{about.spec}</span>}
          </p>
          <p>{about?.title ?? node?.title}</p>
        </div>
        {node && (
          <div className="facts">
            <StateMark state={stateOf(node)} />
            <span>
              {running(node).length} instance{running(node).length === 1 ? '' : 's'}
            </span>
            {node.version !== null && <span>settings version {node.version}</span>}
          </div>
        )}
      </header>
      <div className="split">
        <nav className="submenu" aria-label={`Menu of ${nameOf(id)}`}>
          {entry('status', 'Status', where === 'status')}
          {mayRead && about && (
            <>
              <h4>Settings</h4>
              {topics.map((t) => entry(`settings/${t.id}`, t.label, where === 'settings' && chosen?.id === t.id, changedIn(t.keys)))}
            </>
          )}
          <h4>Products</h4>
          {mayProducts && entry('products', 'Products and prices', where === 'products')}
          {mayRead &&
            entry('parameters', 'Price parameters', where === 'parameters', changedIn([PRICE_PARAMETERS]))}
          <h4>Operation</h4>
          {entry('interfaces', 'Interfaces', where === 'interfaces')}
          {mayRead && entry('databases', 'Databases', where === 'databases')}
          {mayRead && entry('history', 'Versions and history', where === 'history')}
          {mayRestart && entry('restart', 'Restart', where === 'restart')}
        </nav>
        <div className="page">
          {where === 'status' && (
            <article className="panel">
              <h3>What it works with</h3>
              <NeighbourDiagram id={id} schema={about?.schema ?? {}} states={states} />
            </article>
          )}
          {where === 'status' && (
            <article className="panel">
              <h3>Status</h3>
              {!node && <p className="empty">The state of this function is not known here.</p>}
              {node && why(node).map((w) => <p key={w}>{w}</p>)}
              {node && <Instances node={node} />}
            </article>
          )}
          {where === 'settings' && chosen && (
            <article className="panel">
              <h3>{chosen.label}</h3>
              {chosen.help && chosen.help !== chosen.label && <p className="note">{chosen.help}</p>}
              {settingsForm(chosen.keys)}
            </article>
          )}
          {where === 'parameters' && (
            <article className="panel">
              <h3>Price parameters</h3>
              {PRICE_PARAMETERS in properties ? (
                <>
                  <p className="note">
                    Each rule tells the charging function one parameter of a message or an operation of {nameOf(id)}. A price can then
                    ask for it by its name. Choose the operation first, then the parameter: what is possible is offered while you type.
                  </p>
                  {settingsForm([PRICE_PARAMETERS])}
                </>
              ) : (
                <p className="empty">{nameOf(id)} does not tell the charging function any parameter of its messages.</p>
              )}
            </article>
          )}
          {where === 'products' && mayProducts && <FunctionProducts id={id} tells={PRICE_PARAMETERS in properties} can={can} onNew={onNewProduct} />}
          {where === 'interfaces' && (
            <article className="panel">
              <h3>Interfaces</h3>
              {points.length > 0 ? (
                <PointTable points={points} of={id === 'nwdaf-mtlf' ? 'nwdaf' : id} />
              ) : (
                <p className="empty">No numbered reference point of TS 23.501 ends here. Other addresses are under Connections to other functions.</p>
              )}
            </article>
          )}
          {where === 'databases' && mayRead && (
            <article className="panel">
              <h3>Databases</h3>
              {node ? <Databases node={node} canChange={mayChange} /> : <p className="empty">The state of this function is not known here.</p>}
            </article>
          )}
          {where === 'history' && mayRead && (
            <>
              <Versions id={id} view={view} canChange={editable} />
              {node && (
                <article className="panel">
                  <h3>Every change</h3>
                  <History node={node} />
                </article>
              )}
            </>
          )}
          {where === 'restart' && mayRestart && (
            <article className="panel">
              <h3>Restart</h3>
              {node ? <Restart node={node} /> : <p className="empty">The state of this function is not known here.</p>}
            </article>
          )}
          {changed.length > 0 && (
            <aside className="changes" aria-label="Changes that are not sent">
              <strong>
                {changed.length} changed setting{changed.length > 1 ? 's' : ''} of {nameOf(id)}, not sent
              </strong>
              <table>
                <tbody>
                  {changed.map((k) => (
                    <tr key={k}>
                      <td>
                        <a href={link(`find/${k}`)}>{k}</a>
                      </td>
                      <td>{say(view?.content[k])}</td>
                      <td>to {say(data[k])}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
              <label>
                Change reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
              </label>
              <button className="primary" disabled={reason.trim() === ''} onClick={send}>
                Submit change for approval
              </button>
              <button onClick={discard}>Discard</button>
            </aside>
          )}
          <Answer r={answer} />
        </div>
      </div>
    </section>
  );
}

function SettingsForm(props: { about: FunctionInfo; keys: string[]; data: Obj; readonly: boolean; onChange: (d: Obj) => void }) {
  const { about, keys, data, readonly, onChange } = props;
  // `keys` is a new list at each drawing; the form must not start again because of that.
  const [schema] = useState(() => schemaFor(about.schema, keys));
  return <SchemaForm schema={schema} data={data} readonly={readonly} onChange={(d) => onChange((d ?? {}) as Obj)} />;
}

function Versions({ id, view, canChange }: { id: string; view: ConfigView | null; canChange: boolean }) {
  const [reason, setReason] = useState('');
  const [answer, setAnswer] = useState<ApiResult | null>(null);
  if (!view) return null;
  return (
    <article className="panel">
      <h3>Versions</h3>
      {view.versions.length === 0 ? (
        <p className="empty">The settings have not been changed.</p>
      ) : (
        <>
          {canChange && (
            <label className="control">
              Reason for going back * <input value={reason} onChange={(e) => setReason(e.target.value)} />
            </label>
          )}
          <table>
            <thead>
              <tr>
                <th>Version</th>
                <th>By</th>
                <th>Created</th>
                <th>Applied</th>
                <th>Comment</th>
                <th />
              </tr>
            </thead>
            <tbody>
              {view.versions.map((v) => (
                <tr key={v.version}>
                  <td>{v.version}</td>
                  <td>{v.createdBy}</td>
                  <td>{v.createdAt}</td>
                  <td>{v.appliedAt}</td>
                  <td>{v.comment}</td>
                  <td>
                    {canChange && (
                      <button
                        disabled={reason.trim() === ''}
                        onClick={() => void call('POST', `/api/config/${id}/rollback`, { version: v.version, reason }).then(setAnswer)}
                      >
                        Go back to it
                      </button>
                    )}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </>
      )}
      <Answer r={answer} />
    </article>
  );
}

// ---- products of a function ----------------------------------------------------------------------

const priceFor = (ratingGroup: number): Obj => ({ services: [ratingGroup], amount: 1, ...(ratingGroup === 1 ? { unit: 'GB' } : {}) });

function FunctionProducts(props: { id: string; tells: boolean; can: (p: string) => boolean; onNew: (p: Obj) => void }) {
  const { id, tells, can, onNew } = props;
  const [list, setList] = useState<{ id: string; product: Obj }[] | null>(null);
  const [failed, setFailed] = useState(false);
  const [open, setOpen] = useState('');
  const parameters = useParameters();
  useEffect(() => {
    void call('GET', '/api/products').then((r) => {
      setFailed(!r.ok);
      setList(Array.isArray(r.body) ? (r.body as never) : []);
    });
  }, []);
  // "Told by: UAE server": which facts a price can already ask this function for.
  const facts = useMemo(
    () =>
      parameters
        .filter((p) => p.name.startsWith('fact.') && (p.title.split('Told by: ')[1] ?? '').toLowerCase().split(/[^a-z0-9-]+/).includes(id))
        .map((p) => ({ name: p.name.slice(5), title: p.title.split(' Told by: ')[0] })),
    [parameters, id],
  );
  const names = facts.map((f) => f.name);
  const every = handlesEvery(id);
  const services = servicesOf(id);
  const mayPropose = can('product_offering:create') && can('product_offering_price:create');
  const because = (p: Obj) => dependsOn(p, id, names);
  const sold = (list ?? []).filter((r) => every || because(r.product).length > 0);
  const ready = TEMPLATES.filter((t) => t.product && (every || because(t.product).length > 0));
  const nothing = !every && services.length === 0 && facts.length === 0;
  return (
    <>
      <article className="panel">
        <h3>What can be sold with {nameOf(id)}</h3>
        {every && <p>{every}</p>}
        {services.length > 0 && (
          <>
            <p>It carries or charges these services:</p>
            <div className="chips">
              {services.map((s) => (
                <span key={s.ratingGroup} className="chip">
                  {s.title}
                  {mayPropose && (
                    <button onClick={() => onNew({ prices: [priceFor(s.ratingGroup)] })}>
                      New product
                    </button>
                  )}
                </span>
              ))}
            </div>
          </>
        )}
        {facts.length > 0 && (
          <>
            <p>A price can ask for what it already tells:</p>
            <ul>
              {facts.map((f) => (
                <li key={f.name}>
                  <strong>{f.name}</strong>: {f.title}{' '}
                  {mayPropose && (
                    <button onClick={() => onNew({ prices: [{ ...priceFor(services[0]?.ratingGroup ?? 1), when: [{ parameter: `fact.${f.name}` }] }] })}>
                      New product with it
                    </button>
                  )}
                </li>
              ))}
            </ul>
          </>
        )}
        {tells ? (
          <p>
            {nothing ? 'No service is charged at this function itself. ' : ''}
            Any parameter of its messages can become part of a price:{' '}
            <a href={`#/nf/${id}/parameters`}>name it under Price parameters</a>, then ask for it in a product.
          </p>
        ) : nothing ? (
          <p className="empty">
            Nothing is charged at this function, and it does not tell the charging function any parameter, so no product depends on it.
          </p>
        ) : null}
      </article>
      {!nothing && (
        <>
          <article className="panel">
            <h3>On sale and in the catalog</h3>
            {failed ? (
              <p className="errors">The catalog does not answer.</p>
            ) : list === null ? (
              <p>Loading...</p>
            ) : sold.length === 0 ? (
              <p className="empty">No product of the catalog depends on this function yet.</p>
            ) : (
              <ProductTable rows={sold} because={because} open={open} setOpen={setOpen} />
            )}
          </article>
          <article className="panel">
            <h3>Ready products to start from ({ready.length})</h3>
            <Ready list={ready} because={because} onUse={mayPropose ? (t) => onNew(t.product!) : undefined} />
          </article>
        </>
      )}
    </>
  );
}

function ProductTable(props: { rows: { id: string; product: Obj }[]; because: (p: Obj) => string[]; open: string; setOpen: (id: string) => void }) {
  const { rows, because, open, setOpen } = props;
  const one = rows.find((r) => r.id === open);
  return (
    <>
      <table>
        <thead>
          <tr>
            <th>Name</th>
            <th>For</th>
            <th>Why it is here</th>
            <th>Sale</th>
            <th />
          </tr>
        </thead>
        <tbody>
          {rows.slice(0, 100).map(({ id, product: p }) => (
            <tr key={id}>
              <td>{String(p.name)}</td>
              <td>{String(p.segment ?? 'all')}</td>
              <td>{because(p).join(', ') || 'every product is here'}</td>
              <td>{p.sellable ? 'on sale' : 'not on sale'}</td>
              <td>
                <button onClick={() => setOpen(open === id ? '' : id)}>{open === id ? 'Hide' : 'Show'}</button>
              </td>
            </tr>
          ))}
        </tbody>
      </table>
      {rows.length > 100 && <p className="note">The first 100 of {rows.length} are shown. Search for the others under Products.</p>}
      {one && <ProductView product={one.product} />}
    </>
  );
}

/** "0.6 EUR for 1 HOUR and 2 more prices", or what the pass costs. */
const inShort = (product: Obj) => {
  const prices = (product.prices ?? []) as Obj[];
  const currency = String(product.currency ?? 'EUR');
  const term = product.term as Obj | undefined;
  const first = term
    ? `${String(term.price)} ${currency} for ${String(term.amount)} ${String(term.unit)}(s), ${prices.length} service price(s)`
    : `${String(prices[0]?.price)} ${currency} for ${String(prices[0]?.amount)} ${String(prices[0]?.unit)}`;
  return term || prices.length < 2 ? first : `${first} and ${prices.length - 1} more`;
};

/** Ready products as cards, by kind. */
export function Ready({ list, because, onUse }: { list: Template[]; because?: (p: Obj) => string[]; onUse?: (t: Template) => void }) {
  const [search, setSearch] = useState('');
  const [all, setAll] = useState(false);
  const found = list.filter((t) => `${t.name} ${t.idea ?? ''} ${t.group}`.toLowerCase().includes(search.trim().toLowerCase()));
  const shown = all ? found : found.slice(0, 24);
  if (list.length === 0) return <p className="empty">None.</p>;
  return (
    <>
      <div className="toolbar">
        <input aria-label="Find a ready product" placeholder="Find a ready product" value={search} onChange={(e) => setSearch(e.target.value)} />
        <span className="note">
          {shown.length} of {found.length}
        </span>
      </div>
      {[...new Set(shown.map((t) => t.group))].map((g) => (
        <div key={g}>
          <h4>{g}</h4>
          <div className="cards products-ready">
            {shown
              .filter((t) => t.group === g)
              .map((t) => (
                <div key={`${t.number ?? ''}${t.name}`} className="card ready">
                  <strong>{t.name}</strong>
                  {t.idea && <span>{t.idea}</span>}
                  <small>
                    {because ? because(t.product!).join(', ') : inShort(t.product ?? {})}
                    {t.members ? `, ${t.members} members` : ''}
                  </small>
                  {onUse && t.product && <button onClick={() => onUse(t)}>Use it</button>}
                </div>
              ))}
          </div>
        </div>
      ))}
      {!all && found.length > shown.length && <button onClick={() => setAll(true)}>Show all {found.length}</button>}
    </>
  );
}
