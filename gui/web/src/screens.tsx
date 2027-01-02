// The first-increment screens (ADR-0420..0425): onboarding (shop agents), catalog proposals,
// approvals (checkers), NF configuration. Each is shown only if /api/me lists a permission it
// needs -- a convenience; the BFF enforces and audits every call regardless.

import { useCallback, useEffect, useState } from 'react';

import { call, type ApiResult } from './api';
import { prune, SchemaForm } from './forms/SchemaForm';
import type { Schema } from './forms/uischema';
import { validate } from './forms/validate';
import { ProductView } from './products';
import changeSchemaJson from './schemas/provisioning-customer-change.schema.json';
import consentSchemaJson from './schemas/provisioning-consent.schema.json';
import companyLimitSchemaJson from './schemas/provisioning-company-limit.schema.json';
import orderSchemaJson from './schemas/provisioning-customer-order.schema.json';
import tmf620 from './schemas/tmf620.derived.json';

const orderSchema = orderSchemaJson as Schema;
const changeSchema = changeSchemaJson as Schema;
const companyLimitSchema = companyLimitSchemaJson as Schema;
const consentSchema = consentSchemaJson as Schema;

const valid = (schema: Schema, data: unknown): string[] => validate(schema, data);

function Result({ r }: { r: ApiResult | null }) {
  if (!r) return null;
  return (
    <div className={r.ok ? 'result ok' : 'result err'}>
      <strong>{r.status === 0 ? String((r.body as { detail?: string }).detail) : `HTTP ${r.status}`}</strong>
      {r.status !== 0 && <pre>{JSON.stringify(r.body, null, 2)}</pre>}
    </div>
  );
}

// ---- onboarding -------------------------------------------------------------------------------

export function OnboardingScreen() {
  const [data, setData] = useState<unknown>({});
  const [result, setResult] = useState<ApiResult | null>(null);
  const [errors, setErrors] = useState<string[]>([]);
  const [lookup, setLookup] = useState('');
  const [orders, setOrders] = useState<string[]>([]); // this browser tab only, never persisted
  const [schema, setSchema] = useState<Schema>(orderSchema);
  const [change, setChange] = useState<unknown>({});
  const [changeForm, setChangeForm] = useState<Schema>(changeSchema);
  const [changeErrors, setChangeErrors] = useState<string[]>([]);
  const [changeResult, setChangeResult] = useState<ApiResult | null>(null);

  // Runtime augmentation, labelled as such: offer the catalog's existing offerings as choices
  // (the service's foreign key accepts nothing else). Falls back to free text if the list fails.
  useEffect(() => {
    void call('GET', '/api/tmf620/productOffering').then((r) => {
      if (!r.ok || !Array.isArray(r.body) || r.body.length === 0) return;
      const oneOf = (r.body as { id: string; name?: string }[]).map((o) => ({ const: o.id, title: `${o.name ?? o.id} (${o.id})` }));
      const s = structuredClone(orderSchema) as Schema & { properties: Record<string, Schema> };
      s.properties.productOfferingId = { ...s.properties.productOfferingId, oneOf };
      setSchema(s);
      const c = structuredClone(changeSchema) as Schema & { properties: Record<string, Schema> };
      c.properties.productOfferingId = { ...c.properties.productOfferingId, oneOf };
      setChangeForm(c);
    });
  }, []);

  const submitChange = async () => {
    const body = (prune(change) ?? {}) as Record<string, unknown>;
    const errs = valid(changeForm, body);
    if ((body.action === 'modify' || body.action === 'buy') !== Boolean(body.productOfferingId)) errs.push('productOfferingId: needed for modify and buy, and only then');
    if (body.action !== 'buy' && (body.members || body.memberLimits || body.renew)) errs.push('members, memberLimits and renew: only for buy');
    if (body.memberLimits && !body.members) errs.push('memberLimits: needs members');
    setChangeErrors(errs);
    if (errs.length) return;
    if (body.action === 'terminate' && !window.confirm(`End the service of ${String(body.supi)}? The SIM keys are deleted.`)) return;
    const r = await call('POST', '/api/provisioning/customerChange', body);
    setChangeResult(r);
    const id = (r.body as { orderId?: string } | null)?.orderId;
    if (id) setOrders((o) => (o.includes(id) ? o : [id, ...o]));
  };

  const submit = useCallback(async () => {
    const body = prune(data) ?? {};
    const errs = valid(schema, body);
    setErrors(errs);
    if (errs.length) return;
    const r = await call('POST', '/api/provisioning/customerOrder', body);
    // SIM keys leave the form state the moment the order is sent, whatever the outcome.
    setData((d: unknown) => {
      const copy = structuredClone(d ?? {}) as { sim?: Record<string, unknown> };
      if (copy.sim) {
        delete copy.sim.k;
        delete copy.sim.opc;
      }
      return copy;
    });
    setResult(r);
    const id = (r.body as { orderId?: string } | null)?.orderId;
    if (id) setOrders((o) => [id, ...o]);
  }, [data, schema]);

  return (
    <section>
      <h2>Customer onboarding</h2>
      <p className="note">
        Orders are created for your shop only. SIM K and OPc are sent once to the provisioning service and are never shown,
        stored or logged by this GUI. Customer identifiers in responses are masked.
      </p>
      <SchemaForm schema={schema} data={data} onChange={(d) => setData(d)} />
      {errors.length > 0 && (
        <ul className="errors">
          {errors.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
      <button onClick={() => void submit()}>Submit order</button>
      <Result r={result} />
      <h3>Change, suspend, resume or end a service, or add a product for a time</h3>
      <p className="note">
        Works at once: open sessions are closed. After a change of product they come back at the new price.
      </p>
      <SchemaForm schema={changeForm} data={change} onChange={(d) => setChange(d)} />
      {changeErrors.length > 0 && (
        <ul className="errors">
          {changeErrors.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
      <button onClick={() => void submitChange()}>Submit change</button>
      <Result r={changeResult} />
      <IncludedAmounts />
      <h3>Look up an order</h3>
      <input value={lookup} onChange={(e) => setLookup(e.target.value)} placeholder="order id, e.g. ord-shop-a.123" />
      <button onClick={() => void call('GET', `/api/provisioning/customerOrder/${encodeURIComponent(lookup)}`).then(setResult)}>
        Get
      </button>
      {orders.length > 0 && <p>Created in this session: {orders.join(', ')}</p>}
    </section>
  );
}

// ---- what is left of included amounts (ADR-1006) ------------------------------------------------

interface Included {
  product: string;
  productOfferingId: string;
  name: string;
  unit: string;
  left: number;
  held: number;
  until: string;
  leftForThisMember?: number;
}

const amountText = (n: number, unit: string): string =>
  unit === 'octets' ? `${(n / 1e9).toFixed(2)} GB` : unit === 'seconds' ? `${(n / 60).toFixed(1)} min` : n.toLocaleString('en');

function IncludedAmounts() {
  const [supi, setSupi] = useState('');
  const [result, setResult] = useState<ApiResult | null>(null);
  const rows = result?.ok && Array.isArray(result.body) ? (result.body as Included[]) : null;
  return (
    <>
      <h3>What is left of the included amounts</h3>
      <input aria-label="SUPI" value={supi} onChange={(e) => setSupi(e.target.value)} placeholder="imsi-..." />
      <button onClick={() => void call('GET', `/api/provisioning/included/${encodeURIComponent(supi)}`).then(setResult)}>
        Show
      </button>
      {rows === null && <Result r={result} />}
      {rows?.length === 0 && <p>No product of this customer includes an amount now.</p>}
      {rows && rows.length > 0 && (
        <table>
          <thead>
            <tr>
              <th>Product</th>
              <th>Amount</th>
              <th>Left</th>
              <th>Held by open sessions</th>
              <th>Left for this member</th>
              <th>Until</th>
            </tr>
          </thead>
          <tbody>
            {rows.map((a) => (
              <tr key={`${a.productOfferingId} ${a.name} ${a.until}`}>
                <td>{a.product || a.productOfferingId}</td>
                <td>{a.name}</td>
                <td>{amountText(a.left, a.unit)}</td>
                <td>{amountText(a.held, a.unit)}</td>
                <td>{a.leftForThisMember === undefined ? 'no own limit' : amountText(a.leftForThisMember, a.unit)}</td>
                <td>{a.until}</td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </>
  );
}

// ---- company limits (ADR-0987) -----------------------------------------------------------------

export function CompanyLimitsScreen() {
  const [data, setData] = useState<unknown>({});
  const [company, setCompany] = useState('');
  const [errors, setErrors] = useState<string[]>([]);
  const [result, setResult] = useState<ApiResult | null>(null);

  const submit = async () => {
    const body = prune(data) ?? {};
    const errs = valid(companyLimitSchema, body);
    setErrors(errs);
    if (errs.length) return;
    setResult(await call('POST', '/api/provisioning/companyLimit', body));
  };

  return (
    <section>
      <h2>Company limits</h2>
      <p className="note">
        How much of a company&apos;s shared balance each department and each employee may spend. The company&apos;s own limit
        is the balance. A new limit works from the next request for quota; what was already used in the period still counts.
      </p>
      <SchemaForm schema={companyLimitSchema} data={data} onChange={(d) => setData(d)} />
      {errors.length > 0 && (
        <ul className="errors">
          {errors.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
      <button onClick={() => void submit()}>Set limit</button>
      <h3>Show a company</h3>
      <input value={company} onChange={(e) => setCompany(e.target.value)} placeholder="id of the shared balance" />
      <button onClick={() => void call('GET', `/api/provisioning/companyLimit/${encodeURIComponent(company)}`).then(setResult)}>
        Get
      </button>
      <Result r={result} />
    </section>
  );
}

// ---- customer consent (ADR-1065) ----------------------------------------------------------------

export function ConsentScreen() {
  const [data, setData] = useState<unknown>({});
  const [supi, setSupi] = useState('');
  const [errors, setErrors] = useState<string[]>([]);
  const [result, setResult] = useState<ApiResult | null>(null);

  const submit = async () => {
    const body = prune(data) ?? {};
    const errs = valid(consentSchema, body);
    setErrors(errs);
    if (errs.length) return;
    setResult(await call('POST', '/api/provisioning/consent', body));
  };

  return (
    <section>
      <h2>Customer consent</h2>
      <p className="note">
        What a customer agrees to. Only what you fill in is changed. A consent that is taken back works at once: the next
        report of the phone&apos;s place is not passed on. Who recorded it and when is in the audit trail.
      </p>
      <SchemaForm schema={consentSchema} data={data} onChange={(d) => setData(d)} />
      {errors.length > 0 && (
        <ul className="errors">
          {errors.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
      <button onClick={() => void submit()}>Record</button>
      <h3>Show a customer</h3>
      <input value={supi} onChange={(e) => setSupi(e.target.value)} placeholder="imsi-..." />
      <button onClick={() => void call('GET', `/api/provisioning/consent/${encodeURIComponent(supi)}`).then(setResult)}>Get</button>
      <Result r={result} />
    </section>
  );
}

// ---- what a subscriber has in the network (ADR-1110) ---------------------------------------------

interface Slice {
  sst: number;
  sd?: string;
}
interface SubscriberNetwork {
  servingPlmnId: string;
  amData?: {
    gpsis?: string[];
    subscribedUeAmbr?: { uplink: string; downlink: string };
    nssai?: { defaultSingleNssais?: Slice[]; singleNssais?: Slice[] };
    odbPacketServices?: string;
  };
  smsMngData?: { moSmsSubscribed?: boolean; mtSmsSubscribed?: boolean };
}
interface Subscriber {
  networks?: SubscriberNetwork[];
  smPolicyData?: { smPolicySnssaiData?: Record<string, { smPolicyDnnData?: Record<string, unknown> }> };
  hasCredentials: boolean;
}

const sliceName = (s: Slice) => (s.sd ? `${s.sst}-${s.sd}` : String(s.sst));
const yes = (v: boolean | undefined) => (v === undefined ? 'Not set' : v ? 'Yes' : 'No');

function SubscriberRows({ of }: { of: Subscriber }) {
  const dataNetworks = Object.entries(of.smPolicyData?.smPolicySnssaiData ?? {}).map(
    ([slice, d]) => `${slice}: ${Object.keys(d.smPolicyDnnData ?? {}).join(', ') || 'any'}`,
  );
  return (
    <>
      <p>{of.hasCredentials ? 'The keys of the SIM are there. They are never shown.' : 'There are no SIM keys: the phone cannot register.'}</p>
      {(of.networks ?? []).map((n) => {
        const ambr = n.amData?.subscribedUeAmbr;
        const slices = [...(n.amData?.nssai?.defaultSingleNssais ?? []), ...(n.amData?.nssai?.singleNssais ?? [])];
        const rows: [string, string][] = [
          ['Numbers', (n.amData?.gpsis ?? []).join(', ') || '-'],
          ['Slices', [...new Set(slices.map(sliceName))].join(', ') || '-'],
          ['Data networks', dataNetworks.join('; ') || '-'],
          ['Most speed, up', ambr?.uplink ?? 'No limit'],
          ['Most speed, down', ambr?.downlink ?? 'No limit'],
          ['Data is barred', n.amData?.odbPacketServices ?? 'No'],
          ['May send SMS', yes(n.smsMngData?.moSmsSubscribed)],
          ['May get SMS', yes(n.smsMngData?.mtSmsSubscribed)],
        ];
        return (
          <table key={n.servingPlmnId}>
            <caption>In network {n.servingPlmnId}</caption>
            <tbody>
              {rows.map(([name, value]) => (
                <tr key={name}>
                  <th scope="row">{name}</th>
                  <td>{value}</td>
                </tr>
              ))}
            </tbody>
          </table>
        );
      })}
    </>
  );
}

export function SubscriberScreen() {
  const [supi, setSupi] = useState('');
  const [result, setResult] = useState<ApiResult | null>(null);
  return (
    <section>
      <h2>Subscriber data</h2>
      <p className="note">
        What one subscriber may use in the network, as the UDR has it. Slices, data networks, speeds and SMS come from the network
        profile of the product: you set the profiles on the page of the function <b>Provisioning</b>, and change the product of a
        customer under <b>Onboarding</b>.
      </p>
      <input aria-label="Subscriber" value={supi} onChange={(e) => setSupi(e.target.value)} placeholder="imsi-..." />
      <button disabled={supi === ''} onClick={() => void call('GET', `/api/provisioning/subscriber/${encodeURIComponent(supi)}`).then(setResult)}>
        Show
      </button>
      {result?.ok && <SubscriberRows of={result.body as Subscriber} />}
      {result?.ok && (
        <details>
          <summary>All of it</summary>
          <Result r={result} />
        </details>
      )}
      {result && !result.ok && <Result r={result} />}
    </section>
  );
}

// ---- catalog ----------------------------------------------------------------------------------

const catalogResources = {
  productOffering: tmf620.definitions.ProductOffering as Schema,
  productOfferingPrice: tmf620.definitions.ProductOfferingPrice as Schema,
};

export function CatalogScreen({ canPropose }: { canPropose: boolean }) {
  const [res, setRes] = useState<keyof typeof catalogResources>('productOffering');
  const [list, setList] = useState<ApiResult | null>(null);
  const [data, setData] = useState<unknown>({});
  const [reason, setReason] = useState('');
  const [result, setResult] = useState<ApiResult | null>(null);
  const [errors, setErrors] = useState<string[]>([]);
  const refresh = useCallback(() => void call('GET', `/api/tmf620/${res}`).then(setList), [res]);
  useEffect(refresh, [refresh]);

  const propose = async () => {
    const body = prune(data) ?? {};
    const errs = valid(catalogResources[res], body);
    if (!reason.trim()) errs.push('a change reason is required (four-eyes review)');
    setErrors(errs);
    if (errs.length) return;
    setResult(await call('POST', `/api/tmf620/${res}`, body, { 'x-oam-reason': encodeURIComponent(reason) }));
  };
  const rows = Array.isArray(list?.body) ? (list?.body as Record<string, unknown>[]) : [];
  return (
    <section>
      <h2>Product catalog (TMF620)</h2>
      <select value={res} onChange={(e) => setRes(e.target.value as keyof typeof catalogResources)}>
        <option value="productOffering">ProductOffering</option>
        <option value="productOfferingPrice">ProductOfferingPrice</option>
      </select>
      <button onClick={refresh}>Refresh</button>
      <table>
        <thead>
          <tr>
            <th>id</th>
            <th>name</th>
            <th>lifecycleStatus</th>
            <th>version</th>
          </tr>
        </thead>
        <tbody>
          {rows.map((r) => (
            <tr key={String(r.id)}>
              <td>{String(r.id ?? '')}</td>
              <td>{String(r.name ?? '')}</td>
              <td>{String(r.lifecycleStatus ?? '')}</td>
              <td>{String(r.version ?? '')}</td>
            </tr>
          ))}
        </tbody>
      </table>
      {canPropose && (
        <>
          <h3>Propose a new {res} (needs a second person's approval)</h3>
          <SchemaForm key={res} schema={catalogResources[res]} data={data} onChange={(d) => setData(d)} />
          <label>
            Change reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          </label>
          {errors.length > 0 && (
            <ul className="errors">
              {errors.map((e) => (
                <li key={e}>{e}</li>
              ))}
            </ul>
          )}
          <button onClick={() => void propose()}>Submit for approval</button>
          <Result r={result} />
        </>
      )}
    </section>
  );
}

// ---- approvals --------------------------------------------------------------------------------

interface Approval {
  id: string;
  permission: string;
  target: string;
  requestedBy: string;
  requestedAt: string;
  reason: string;
  status: string;
  canDecide: boolean;
  payload: unknown;
}

const isProduct = (p: unknown): p is { product: Record<string, unknown> } =>
  typeof p === 'object' && p !== null && 'product' in p;

export function ApprovalsScreen() {
  const [items, setItems] = useState<Approval[]>([]);
  const [result, setResult] = useState<ApiResult | null>(null);
  const [why, setWhy] = useState<Record<string, string>>({});
  const refresh = useCallback(
    () => void call('GET', '/api/approvals').then((r) => setItems(Array.isArray(r.body) ? (r.body as Approval[]) : [])),
    [],
  );
  useEffect(refresh, [refresh]);
  const decide = async (id: string, decision: 'approve' | 'reject') => {
    setResult(await call('POST', `/api/approvals/${id}/decision`, { decision, reason: why[id] ?? '' }));
    refresh();
  };
  return (
    <section>
      <h2>Approvals (four-eyes)</h2>
      <p className="note">A second person decides. Your own requests are here without buttons: nobody can approve what they asked for.</p>
      <button onClick={refresh}>Refresh</button>
      {items.map((a) => (
        <article key={a.id} className="approval">
          <header>
            <strong>{a.permission}</strong> {a.target} -- {a.status} -- by {a.requestedBy} at {a.requestedAt}
          </header>
          <p>Reason: {a.reason}</p>
          {isProduct(a.payload) && <ProductView product={a.payload.product} />}
          <details>
            <summary>Proposed content</summary>
            <pre>{JSON.stringify(a.payload, null, 2)}</pre>
          </details>
          {a.canDecide && (
            <div>
              <input placeholder="decision reason *" value={why[a.id] ?? ''} onChange={(e) => setWhy({ ...why, [a.id]: e.target.value })} />
              <button onClick={() => void decide(a.id, 'approve')}>Approve</button>
              <button onClick={() => void decide(a.id, 'reject')}>Reject</button>
            </div>
          )}
        </article>
      ))}
      <Result r={result} />
    </section>
  );
}
