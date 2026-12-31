// ADR-1043: what the network knows that a price can depend on (the facts of ADR-1003), and how a charge
// came about (ADR-0867).
import { useState } from 'react';

import { call, type ApiResult } from './api';
import { ParameterPicker, useParameters, ValueInput } from './parameters';

const say = (v: unknown) => (typeof v === 'boolean' ? (v ? 'yes' : 'no') : typeof v === 'string' ? v : JSON.stringify(v));

export function ChargingScreen({ canSet, canExplain }: { canSet: boolean; canExplain: boolean }) {
  const all = useParameters();
  const [subject, setSubject] = useState('');
  const [facts, setFacts] = useState<Record<string, unknown> | null>(null);
  const [fact, setFact] = useState('');
  const [value, setValue] = useState<unknown>(undefined);
  const [until, setUntil] = useState('');
  const [reason, setReason] = useState('');
  const [error, setError] = useState<string | null>(null);
  const [ref, setRef] = useState('');
  const [charge, setCharge] = useState<ApiResult | null>(null);
  const about = (name: string) => all.find((p) => p.name === `fact.${name.replace(/^fact\./, '')}`);
  const problem = (r: ApiResult) => String((r.body as { detail?: string } | null)?.detail ?? `HTTP ${r.status}`);
  const show = async () => {
    const r = await call('GET', `/api/charging/facts/${encodeURIComponent(subject)}`);
    setFacts(r.ok ? (r.body as Record<string, unknown>) : null);
    setError(r.ok ? null : problem(r));
  };
  const set = async (name: string, to: unknown) => {
    if (!reason.trim()) return setError('a reason is required: it changes what somebody pays');
    const body = { value: to, ...(until && to !== null ? { until: new Date(until).toISOString() } : {}) };
    const r = await call('POST', `/api/charging/facts/${encodeURIComponent(subject)}/${encodeURIComponent(name)}`, body, {
      'x-oam-reason': encodeURIComponent(reason),
    });
    if (!r.ok) return setError(problem(r));
    await show();
  };
  return (
    <section className="products">
      <h2>What prices depend on</h2>
      <p className="note">
        The network functions tell the charging function what is true now, and a price can ask for it. A subject is a customer
        (imsi-...), a slice (slice-1-000001) or &quot;network&quot;.
      </p>
      <input aria-label="Subject" value={subject} placeholder="imsi-..., slice-..., network" onChange={(e) => setSubject(e.target.value.trim())} />
      <button disabled={!subject} onClick={() => void show()}>
        Show facts
      </button>
      {facts && (
        <table>
          <thead>
            <tr>
              <th>Fact</th>
              <th>Meaning</th>
              <th>Now</th>
              {canSet && <th />}
            </tr>
          </thead>
          <tbody>
            {Object.entries(facts).map(([name, v]) => (
              <tr key={name}>
                <td>{name}</td>
                <td>{about(name)?.title}</td>
                <td>{say(v)}</td>
                {canSet && (
                  <td>
                    <button onClick={() => void set(name.replace(/^fact\./, ''), null)}>Forget</button>
                  </td>
                )}
              </tr>
            ))}
            {Object.keys(facts).length === 0 && (
              <tr>
                <td colSpan={4}>Nothing is known.</td>
              </tr>
            )}
          </tbody>
        </table>
      )}
      {canSet && facts && (
        <div className="rule">
          <ParameterPicker
            facts
            label="Fact"
            value={fact}
            onChange={(f) => {
              setFact(f);
              setValue(undefined);
            }}
          />
          <ValueInput key={`${fact} ${about(fact)?.type}`} label="Value" parameter={about(fact)} value={value} onChange={setValue} />
          <label>
            Until <input type="datetime-local" value={until} onChange={(e) => setUntil(e.target.value)} />
          </label>
          <label>
            Reason * <input value={reason} onChange={(e) => setReason(e.target.value)} />
          </label>
          <button disabled={!fact || value === undefined || typeof value === 'object'} onClick={() => void set(fact, value)}>
            Set
          </button>
        </div>
      )}
      {error && <p className="errors">{error}</p>}
      {canExplain && (
        <>
          <h2>How a charge came about</h2>
          <input aria-label="Reference of the charge" value={ref} placeholder="charging data reference of the record" onChange={(e) => setRef(e.target.value.trim())} />
          <button disabled={!ref} onClick={() => void call('GET', `/api/charging/charges/${encodeURIComponent(ref)}`).then(setCharge)}>
            Explain
          </button>
          {charge && (charge.ok ? <pre>{JSON.stringify(charge.body, null, 2)}</pre> : <p className="errors">{problem(charge)}</p>)}
        </>
      )}
    </section>
  );
}
