// ADR-1043: a whole product in one form -- its prices with every rule that the CHF knows -- and the
// purses. What can be entered comes from product.schema.json: a rule that is added there is a field
// here. One proposal makes the offering and all its prices once a second person approves.
import { useCallback, useEffect, useMemo, useState } from 'react';

import { call, type ApiResult } from './api';
import { Ready } from './functions';
import { prune, SchemaForm } from './forms/SchemaForm';
import type { Schema } from './forms/uischema';
import { validate } from './forms/validate';
import { SERVICES, TEMPLATES, type Template } from './menus';
import { ParameterPicker, useParameters, ValueInput } from './parameters';
import productSchemaJson from './schemas/product.schema.json';
import purseSchemaJson from './schemas/provisioning-purse.schema.json';

type Obj = Record<string, unknown>;
const productSchema = productSchemaJson as unknown as Schema;
const priceSchema = ((productSchema.properties as Record<string, Schema>).prices.items ?? {}) as Schema;
const templates = TEMPLATES;
const services = SERVICES;
const words = (key: string) => key.replace(/([a-z0-9])([A-Z])/g, '$1 $2').replace(/^./, (c) => c.toUpperCase());
const serviceName = (group: unknown) => services.find((s) => s.ratingGroup === group)?.title ?? `rating group ${String(group)}`;

function Outcome({ r }: { r: ApiResult | null }) {
  if (!r) return null;
  const body = (r.body ?? {}) as Obj;
  const said = r.status === 202 ? 'Proposed. A second person decides under Approvals.' : r.ok ? 'Done.' : String(body.detail ?? body.title ?? 'Refused.');
  return (
    <div className={r.ok ? 'result ok' : 'result err'}>
      <strong>{said}</strong> {r.status !== 0 && `(HTTP ${r.status})`}
      {r.status !== 0 && <pre>{JSON.stringify(r.body, null, 2)}</pre>}
    </div>
  );
}

function Errors({ errors }: { errors: string[] }) {
  return errors.length ? (
    <ul className="errors">
      {errors.map((e) => (
        <li key={e}>{e}</li>
      ))}
    </ul>
  ) : null;
}

// ---- a product in words -------------------------------------------------------------------------

const TESTS: Record<string, string> = {
  is: 'is',
  isNot: 'is not',
  atLeast: 'is at least',
  atMost: 'is at most',
  between: 'is between',
  startsWith: 'starts with',
  isThere: 'is there',
  isMissing: 'is missing',
};
const shown = (v: unknown): string =>
  Array.isArray(v) ? v.map(shown).join(' or ') : typeof v === 'boolean' ? (v ? 'yes' : 'no') : typeof v === 'object' && v ? JSON.stringify(v) : String(v ?? '');
const condition = (c: Obj): string =>
  `${String(c.parameter ?? c.fact)} ${TESTS[String(c.test)]} ${
    c.test === 'between' && Array.isArray(c.value) ? c.value.join(' and ') : shown(c.value)
  }`.trim();

export function ProductView({ product }: { product: Obj }) {
  const prices = (product.prices ?? []) as Obj[];
  const currency = String(product.currency ?? 'EUR');
  const term = product.term as Obj | undefined;
  return (
    <div className="product-view">
      <p>
        <strong>{String(product.name)}</strong>
        {product.segment ? `, for ${String(product.segment)}s` : ''}
        {term ? `, ${shown(term.price)} ${currency} for ${shown(term.amount)} ${String(term.unit)}(s)` : ''}
        {product.speedProfile ? `, speed profile ${String(product.speedProfile)}` : ''}
        {product.description ? `. ${String(product.description)}` : ''}
      </p>
      <table>
        <thead>
          <tr>
            <th>Price</th>
            <th>For</th>
            <th>Costs</th>
            <th>Rules</th>
          </tr>
        </thead>
        <tbody>
          {prices.map((p, i) => {
            const rules = Object.keys(p).filter((k) => !['name', 'services', 'amount', 'unit', 'price', 'when'].includes(k));
            return (
              <tr key={i}>
                <td>{String(p.name ?? '')}</td>
                <td>{((p.services ?? []) as unknown[]).map(serviceName).join(', ')}</td>
                <td>
                  {shown(p.price)} {currency} for {shown(p.amount)} {String(p.unit)}
                </td>
                <td>
                  <ul>
                    {((p.when ?? []) as Obj[]).map((c, n) => (
                      <li key={n}>only when {condition(c)}</li>
                    ))}
                    {rules.map((k) => {
                      const v = p[k] as Obj;
                      return (
                        <li key={k}>
                          {words(k)}:{' '}
                          {k === 'included'
                            ? `${shown(v.amount)} ${String(v.unit)} "${String(v.name)}", then ${v.then === 'stop' ? 'it stops' : 'it is paid'}`
                            : v && typeof v === 'object' && 'fact' in v
                              ? condition(v) +
                                (v.otherwisePercent !== undefined ? `, otherwise ${shown(v.otherwisePercent)} %` : '') +
                                (v.message ? `, SMS "${String(v.message)}"` : '')
                              : shown(p[k])}
                        </li>
                      );
                    })}
                  </ul>
                </td>
              </tr>
            );
          })}
        </tbody>
      </table>
      {Array.isArray(product.notShown) && <p className="errors">This screen does not know: {(product.notShown as string[]).join(', ')}</p>}
    </div>
  );
}

// ---- fields made from the schema ----------------------------------------------------------------

function Field(props: { name: string; schema: Schema; value: unknown; onChange: (v: unknown) => void; required?: boolean; at: string; of?: Obj }) {
  const { name, schema, value, onChange, required, at, of } = props;
  const all = useParameters();
  const label = `${at} ${words(name)}`;
  const entry = (() => {
    const marker = (schema as Obj)['x-parameter'];
    if (marker) {
      return <ParameterPicker facts={marker === 'fact'} label={label} value={String(value ?? '')} onChange={(v) => onChange(v || undefined)} />;
    }
    if (schema.enum) {
      return (
        <select aria-label={label} value={String(value ?? '')} onChange={(e) => onChange(e.target.value || undefined)}>
          <option value="" />
          {(schema.enum as string[]).map((o) => (
            <option key={o} value={o}>
              {TESTS[o] ?? o}
            </option>
          ))}
        </select>
      );
    }
    if (schema.type === 'boolean') {
      return <input type="checkbox" aria-label={label} checked={value === true} onChange={(e) => onChange(e.target.checked || undefined)} />;
    }
    if (schema.type === 'number' || schema.type === 'integer') {
      return (
        <input
          type="number"
          step="any"
          className="short"
          aria-label={label}
          value={value === undefined ? '' : String(value)}
          onChange={(e) => onChange(e.target.value === '' ? undefined : Number(e.target.value))}
        />
      );
    }
    if (schema.type === undefined) {
      if (of?.test === 'isThere' || of?.test === 'isMissing') return null;
      const named = of?.fact ? `fact.${String(of.fact)}` : of?.parameter;
      const parameter = all.find((p) => p.name === named);
      return <ValueInput key={`${String(named)} ${parameter?.type}`} parameter={parameter} label={label} value={value} onChange={onChange} />;
    }
    return <input aria-label={label} value={String(value ?? '')} onChange={(e) => onChange(e.target.value || undefined)} />;
  })();
  return (
    <label className="field" title={schema.description}>
      <span>
        {words(name)}
        {required ? ' *' : ''}
      </span>
      {entry}
    </label>
  );
}

function Fields(props: { schema: Schema; value: Obj; onChange: (v: Obj) => void; at: string; only?: string[] }) {
  const { schema, value, onChange, at, only } = props;
  const properties = (schema.properties ?? {}) as Record<string, Schema>;
  const required = (schema.required ?? []) as string[];
  return (
    <span className="fields">
      {Object.entries(properties)
        .filter(([k]) => !only || only.includes(k))
        .map(([k, s]) => (
          <Field
            key={k}
            name={k}
            schema={s}
            at={at}
            required={required.includes(k)}
            value={value[k]}
            of={value}
            onChange={(v) => {
              const next = { ...value, [k]: v };
              if (v === undefined || (k === 'test' && (v === 'isThere' || v === 'isMissing'))) delete next[v === undefined ? k : 'value'];
              onChange(next);
            }}
          />
        ))}
    </span>
  );
}

const PLAIN = ['name', 'amount', 'unit', 'price'];

function PriceEditor(props: { price: Obj; index: number; count: number; onChange: (p: Obj) => void; onMove: (by: number) => void; onRemove: () => void }) {
  const { price, index, count, onChange, onMove, onRemove } = props;
  const properties = priceSchema.properties as Record<string, Schema>;
  const rules = Object.keys(properties).filter((k) => ![...PLAIN, 'services', 'when'].includes(k));
  const chosen = (price.services ?? []) as number[];
  const when = (price.when ?? []) as Obj[];
  const conditionSchema = properties.when.items as Schema;
  const at = `Price ${index + 1}`;
  const set = (key: string, v: unknown) => {
    const next = { ...price, [key]: v };
    if (v === undefined) delete next[key];
    onChange(next);
  };
  return (
    <fieldset className="price">
      <legend>
        {at}
        <button type="button" disabled={index === 0} onClick={() => onMove(-1)}>
          Up
        </button>
        <button type="button" disabled={index === count - 1} onClick={() => onMove(1)}>
          Down
        </button>
        <button type="button" disabled={count === 1} onClick={onRemove}>
          Remove price
        </button>
      </legend>
      <Fields schema={priceSchema} only={PLAIN} value={price} onChange={onChange} at={at} />
      <details className="services" open={chosen.length === 0}>
        <summary>Services *: {chosen.length ? chosen.map(serviceName).join(', ') : 'choose at least one'}</summary>
        {services.map((s) => (
          <label key={s.ratingGroup}>
            <input
              type="checkbox"
              checked={chosen.includes(s.ratingGroup)}
              onChange={(e) => set('services', e.target.checked ? [...chosen, s.ratingGroup] : chosen.filter((g) => g !== s.ratingGroup))}
            />
            {s.title}
          </label>
        ))}
        <label>
          Other rating groups
          <input
            aria-label={`${at} other rating groups`}
            defaultValue={chosen.filter((g) => !services.some((s) => s.ratingGroup === g)).join(', ')}
            onBlur={(e) => {
              const other = e.target.value.split(',').map((x) => x.trim()).filter((x) => /^\d+$/.test(x)).map(Number);
              set('services', [...chosen.filter((g) => services.some((s) => s.ratingGroup === g)), ...other]);
            }}
          />
        </label>
      </details>
      {when.map((c, n) => (
        <div key={n} className="rule">
          <strong>{n === 0 ? 'Only when' : 'and'}</strong>
          <Fields
            schema={conditionSchema}
            value={c}
            at={`${at} condition ${n + 1}`}
            onChange={(v) => {
              if (v.parameter !== c.parameter) delete v.value;
              set('when', when.map((x, i) => (i === n ? v : x)));
            }}
          />
          <button type="button" onClick={() => set('when', when.length > 1 ? when.filter((_, i) => i !== n) : undefined)}>
            Remove
          </button>
        </div>
      ))}
      {rules
        .filter((k) => k in price)
        .map((k) => (
          <div key={k} className="rule">
            {properties[k].type === 'object' ? (
              <>
                <strong title={properties[k].description}>{words(k)}</strong>
                <Fields schema={properties[k]} value={(price[k] ?? {}) as Obj} at={`${at} ${words(k)}`} onChange={(v) => set(k, v)} />
              </>
            ) : (
              <Field name={k} schema={properties[k]} at={at} value={price[k]} onChange={(v) => onChange({ ...price, [k]: v })} />
            )}
            <span className="note">{properties[k].description}</span>
            <button type="button" onClick={() => set(k, undefined)}>
              Remove
            </button>
          </div>
        ))}
      <select
        aria-label={`${at} add a rule`}
        value=""
        onChange={(e) => {
          const k = e.target.value;
          if (k === 'when') set('when', [...when, { test: 'is' }]);
          else if (k) set(k, properties[k].type === 'object' ? {} : properties[k].type === 'boolean' ? true : null);
        }}
      >
        <option value="">Add a rule ...</option>
        <option value="when">Only when: any parameter or fact</option>
        {rules
          .filter((k) => !(k in price))
          .map((k) => (
            <option key={k} value={k}>
              {words(k)}: {properties[k].description}
            </option>
          ))}
      </select>
    </fieldset>
  );
}

const EMPTY: Obj = { prices: [{ amount: 1, unit: 'GB' }] };
const TOP = ['name', 'description', 'segment', 'currency', 'speedProfile'];

function TemplateChoice({ list, label, onChoose }: { list: Template[]; label: string; onChoose: (t: Template) => void }) {
  const groups = [...new Set(list.map((t) => t.group))];
  return (
    <select aria-label={label} value="" onChange={(e) => e.target.value !== '' && onChoose(list[Number(e.target.value)])}>
      <option value="">Start from a ready one ...</option>
      {groups.map((g) => (
        <optgroup key={g} label={g}>
          {list.map((t, i) =>
            t.group === g ? (
              <option key={i} value={i}>
                {t.number ? `${t.number}. ` : ''}
                {t.name}
                {t.idea ? `: ${t.idea}` : ''}
              </option>
            ) : null,
          )}
        </optgroup>
      ))}
    </select>
  );
}

export type ProductsView = 'list' | 'ready' | 'new';

export function ProductsScreen(props: { view: ProductsView; canPropose: boolean; draft: Obj | null; onDraftTaken: () => void }) {
  const { view, canPropose, draft, onDraftTaken } = props;
  const [list, setList] = useState<{ id: string; product: Obj }[] | null>(null);
  const [filter, setFilter] = useState('');
  const [open, setOpen] = useState('');
  const [product, setProduct] = useState<Obj>(EMPTY);
  const [version, setVersion] = useState(0); // a new form for each template, so no old text stays
  const [template, setTemplate] = useState<Template | null>(null);
  const [reason, setReason] = useState('');
  const [errors, setErrors] = useState<string[]>([]);
  const [result, setResult] = useState<ApiResult | null>(null);
  const refresh = useCallback(
    () => void call('GET', '/api/products').then((r) => (Array.isArray(r.body) ? setList(r.body as never) : (setList([]), setResult(r)))),
    [],
  );
  useEffect(refresh, [refresh]);
  const rows = useMemo(
    () => (list ?? []).filter((r) => `${r.id} ${String(r.product.name)}`.toLowerCase().includes(filter.toLowerCase())),
    [list, filter],
  );
  const start = (from: Obj, t: Template | null) => {
    const next = structuredClone(from);
    delete next.notShown;
    setProduct(next);
    setTemplate(t);
    setVersion((v) => v + 1);
    setErrors([]);
    setResult(null);
  };
  useEffect(() => {
    if (!draft) return;
    start(draft, null);
    onDraftTaken();
  }, [draft, onDraftTaken]);
  const send = async (path: string, body: unknown) => {
    if (!reason.trim()) return setErrors(['a change reason is required: a second person decides']);
    setErrors([]);
    setResult(await call('POST', path, body, { 'x-oam-reason': encodeURIComponent(reason) }));
  };
  const propose = () => {
    const body = (prune(product) ?? {}) as Obj;
    const errs = validate(productSchema, body);
    if (errs.length) return setErrors(errs);
    void send('/api/products', body);
  };
  const properties = productSchema.properties as Record<string, Schema>;
  const prices = (product.prices ?? []) as Obj[];
  const setPrices = (next: Obj[]) => setProduct({ ...product, prices: next });
  return (
    <section className="products">
      <h2>{view === 'list' ? 'Products' : view === 'ready' ? 'Ready products' : 'New product'}</h2>
      {view === 'ready' && (
        <>
          <p className="note">
            The products of the release tests. Use one as it is, or change its prices and rules before you propose it. Some ask for a
            fact that a function or a partner has to tell first.
          </p>
          <Ready
            list={templates.filter((t) => t.product)}
            onUse={
              canPropose
                ? (t) => {
                    start(t.product!, t);
                    window.location.hash = '#/products/new';
                  }
                : undefined
            }
          />
        </>
      )}
      {view === 'list' && (
      <>
      <p className="toolbar">
        <input value={filter} placeholder="search for a product" onChange={(e) => setFilter(e.target.value)} />{' '}
        <button onClick={refresh}>Refresh</button> {list === null ? 'Loading...' : `${rows.length} of ${list.length} products`}
      </p>
      <table>
        <thead>
          <tr>
            <th>Id</th>
            <th>Name</th>
            <th>For</th>
            <th>Prices</th>
            <th>Term</th>
            <th>Sale</th>
            <th />
          </tr>
        </thead>
        <tbody>
          {rows.slice(0, 200).map(({ id, product: p }) => {
            const term = p.term as Obj | undefined;
            return (
              <tr key={id}>
                <td>{id}</td>
                <td>{String(p.name)}</td>
                <td>{String(p.segment ?? 'all')}</td>
                <td>{(p.prices as Obj[]).length}</td>
                <td>{term ? `${shown(term.amount)} ${String(term.unit)}(s), ${shown(term.price)} ${String(p.currency ?? 'EUR')}` : ''}</td>
                <td>{p.sellable ? 'on sale' : 'not on sale'}</td>
                <td>
                  <button onClick={() => setOpen(open === id ? '' : id)}>{open === id ? 'Hide' : 'Show'}</button>
                  {canPropose && (
                    <>
                      <button
                        onClick={() => {
                          start(p, null);
                          window.location.hash = '#/products/new';
                        }}
                      >
                        Copy and change
                      </button>
                      <button onClick={() => void send(`/api/products/${encodeURIComponent(id)}/sale`, { sellable: !p.sellable })}>
                        {p.sellable ? 'Take out of sale' : 'Sell again'}
                      </button>
                    </>
                  )}
                </td>
              </tr>
            );
          })}
        </tbody>
      </table>
      {rows.length > 200 && <p className="note">The first 200 are shown: search for the others.</p>}
      {canPropose && (
        <label className="control">
          Change reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          <span className="note">It is needed to take a product out of sale, or to sell it again.</span>
        </label>
      )}
      <Errors errors={errors} />
      {open && rows.some((r) => r.id === open) && <ProductView product={rows.find((r) => r.id === open)!.product} />}
      </>
      )}
      {view === 'new' && !canPropose && <p className="empty">You can look at products, not propose them.</p>}
      {view === 'new' && canPropose && (
        <>
          <p className="note">
            Customers keep the product they bought. To change one, copy it, propose the new one and take the old one out of sale.
          </p>
          <p>
            <TemplateChoice label="Product template" list={templates.filter((t) => t.product)} onChoose={(t) => start(t.product!, t)} />{' '}
            <button onClick={() => start(EMPTY, null)}>Empty form</button>
          </p>
          {template && (
            <p className="note">
              {template.idea}
              {template.purse ? ' This one also needs a purse: open it under Purses with the same name.' : ''}
              {template.members ? ` It is sold to a buyer with ${template.members} members (Onboarding, "buy").` : ''}
              {JSON.stringify(template.product).includes('"@') ? ' Replace each "@name" by the balance of that person.' : ''}
            </p>
          )}
          <div key={version}>
            <Fields schema={productSchema} only={TOP} value={product} onChange={setProduct} at="Product" />
            <fieldset className="price">
              <legend>
                <label>
                  <input
                    type="checkbox"
                    checked={product.term !== undefined}
                    onChange={(e) => {
                      const next = { ...product, term: { amount: 30, unit: 'day', price: 0 } } as Obj;
                      if (!e.target.checked) delete next.term;
                      setProduct(next);
                    }}
                  />
                  It is a pass or a package: paid once, and it ends
                </label>
              </legend>
              {product.term !== undefined && (
                <Fields schema={properties.term} value={product.term as Obj} at="Term" onChange={(v) => setProduct({ ...product, term: v })} />
              )}
            </fieldset>
            {prices.map((p, i) => (
              <PriceEditor
                key={`${version}-${i}-${prices.length}`}
                price={p}
                index={i}
                count={prices.length}
                onChange={(v) => setPrices(prices.map((x, n) => (n === i ? v : x)))}
                onRemove={() => setPrices(prices.filter((_, n) => n !== i))}
                onMove={(by) => {
                  const next = [...prices];
                  [next[i], next[i + by]] = [next[i + by], next[i]];
                  setPrices(next);
                  setVersion((v) => v + 1);
                }}
              />
            ))}
            <button type="button" onClick={() => setPrices([...prices, { amount: 1, unit: 'GB' }])}>
              Add a price
            </button>
          </div>
          <h3>What will be proposed</h3>
          <ProductView product={{ name: '(no name)', ...((prune(product) ?? {}) as Obj) }} />
          <label>
            Change reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          </label>
          <Errors errors={errors} />
          <button className="primary" onClick={propose}>Propose product</button>
        </>
      )}
      <Outcome r={result} />
    </section>
  );
}

// ---- purses -------------------------------------------------------------------------------------

const purseSchema = purseSchemaJson as unknown as Schema;

export function PursesScreen() {
  const [data, setData] = useState<unknown>({});
  const [errors, setErrors] = useState<string[]>([]);
  const [result, setResult] = useState<ApiResult | null>(null);
  const [name, setName] = useState('');
  const [people, setPeople] = useState('');
  const [purse, setPurse] = useState<Obj | null>(null);
  const act = async (method: 'GET' | 'POST', what: string, body?: unknown) => {
    const r = await call(method, `/api/provisioning/purse/${encodeURIComponent(name)}${what}`, body);
    setPurse(r.ok ? (r.body as Obj) : null);
    setResult(r.ok ? null : r);
  };
  const open = async () => {
    const body = (prune(data) ?? {}) as Obj;
    const errs = validate(purseSchema, body);
    if ((body.owner === undefined) === (body.owners === undefined)) errs.push('either owner or owners');
    if ((body.payTo === undefined) !== (body.confirmBy === undefined)) errs.push('payTo and confirmBy go together');
    setErrors(errs);
    if (errs.length) return;
    const r = await call('POST', '/api/provisioning/purse', body);
    setResult(r);
    if (r.ok) {
      setName(String(body.purse));
      setPurse(r.body as Obj);
    }
  };
  const list = people.split(',').map((s) => s.trim()).filter(Boolean);
  return (
    <section>
      <h2>Purses</h2>
      <p className="note">
        A balance with a purpose: it is filled from its owners, only its members spend it, and what is left goes back. How much each
        member can spend is set under Company limits, with the name of the purse as the company.
      </p>
      <TemplateChoice label="Purse template" list={templates.filter((t) => t.purse)} onChoose={(t) => setData(structuredClone(t.purse))} />
      <SchemaForm schema={purseSchema} data={data} onChange={(d) => setData(d)} />
      <Errors errors={errors} />
      <button onClick={() => void open()}>Open purse</button>
      <h3>A purse</h3>
      <input value={name} onChange={(e) => setName(e.target.value)} placeholder="name of the purse" aria-label="Name of the purse" />
      <button disabled={!name} onClick={() => void act('GET', '')}>
        Show purse
      </button>
      {purse && (
        <>
          <table>
            <tbody>
              {Object.entries(purse).map(([k, v]) => (
                <tr key={k}>
                  <th>{words(k)}</th>
                  <td>{Array.isArray(v) ? v.join(', ') : shown(v)}</td>
                </tr>
              ))}
            </tbody>
          </table>
          {purse.state === 'open' && (
            <p>
              <input value={people} onChange={(e) => setPeople(e.target.value)} placeholder="members, with commas" aria-label="Members" />
              <button disabled={!list.length} onClick={() => void act('POST', '/members', { add: list })}>
                Add members
              </button>
              <button disabled={!list.length} onClick={() => void act('POST', '/members', { remove: list })}>
                Remove members
              </button>
              {((purse.confirmBy ?? []) as string[])
                .filter((who) => !((purse.confirmed ?? []) as string[]).includes(who))
                .map((who) => (
                  <button key={who} onClick={() => void act('POST', '/confirm', { party: who })}>
                    {who} confirmed
                  </button>
                ))}
              <button onClick={() => window.confirm(`Close ${name}? What is left is given back.`) && void act('POST', '/close', {})}>
                Close purse
              </button>
            </p>
          )}
        </>
      )}
      <Outcome r={result} />
    </section>
  );
}
