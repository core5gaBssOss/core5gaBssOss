// ADR-1042: every parameter that a price can depend on. The list is made from the 3GPP YAML, the
// Diameter dictionary and the CHF's source (gui/schema-gen/derive_charging_parameters.py), and is
// only loaded with this screen. A name that is not in it can be typed: the CHF takes any.
import { useEffect, useMemo, useState } from 'react';

export interface Parameter {
  name: string;
  title: string;
  type: string;
  enum?: string[];
}

let loaded: Promise<Parameter[]> | null = null;

function load(): Promise<Parameter[]> {
  loaded ??= import('./schemas/charging-parameters.json').then(({ default: d }) => {
    const plain = (list: { name: string; type: string; enum?: unknown }[], where: string) =>
      list.map((p) => ({ name: p.name, type: p.type, enum: p.enum as string[] | undefined, title: where }));
    const avps = (d.avps as string[]).flatMap((avp) =>
      ['Gy', 'Ro'].flatMap((protocol) =>
        [
          ['', 'string', 'text'],
          ['.u32', 'integer', '32-bit number'],
          ['.u64', 'integer', '64-bit number'],
          ['.hex', 'string', 'octets in hex'],
        ].map(([form, type, said]) => ({ name: `${protocol}.**.${avp}${form}`, type, title: `Diameter ${protocol}, ${said}` })),
      ),
    );
    return [
      ...(d.common as Parameter[]),
      ...(d.facts as (Parameter & { from: string })[]).map((f) => ({ ...f, title: `${f.title}. Told by: ${f.from}` })),
      ...plain(d.n40 as never, 'N40 (TS 32.291)'),
      ...plain(d.cap as never, 'CAP (TS 29.078)'),
      ...avps,
    ];
  });
  return loaded;
}

export function useParameters(): Parameter[] {
  const [all, setAll] = useState<Parameter[]>([]);
  useEffect(() => void load().then(setAll), []);
  return all;
}

const SHOWN = 40;

export function ParameterPicker(props: { value: string; onChange: (name: string) => void; facts?: boolean; label: string }) {
  const { value, onChange, facts, label } = props;
  const all = useParameters();
  const [open, setOpen] = useState(false);
  const found = useMemo(() => {
    const list = facts ? all.filter((p) => p.name.startsWith('fact.')).map((p) => ({ ...p, name: p.name.slice(5) })) : all;
    const words = value.toLowerCase().split(/\s+/).filter(Boolean);
    const exact = list.some((p) => p.name === value);
    return exact ? list : list.filter((p) => words.every((w) => `${p.name} ${p.title}`.toLowerCase().includes(w)));
  }, [all, value, facts]);
  return (
    <span className="picker">
      <input
        aria-label={label}
        value={value}
        placeholder={facts ? 'search for a fact' : 'search: slice, tac, 5qi, RAT, Called-Station ...'}
        onChange={(e) => onChange(e.target.value)}
        onFocus={() => setOpen(true)}
        onBlur={() => window.setTimeout(() => setOpen(false), 200)}
      />
      {open && (
        <ul>
          {found.slice(0, SHOWN).map((p) => (
            <li key={p.name}>
              <button
                type="button"
                onMouseDown={(e) => e.preventDefault()}
                onClick={() => {
                  onChange(p.name);
                  setOpen(false);
                }}
              >
                <code>{p.name}</code> {p.title}
              </button>
            </li>
          ))}
          <li className="note">
            {found.length > SHOWN ? `${found.length - SHOWN} more: type more of the name` : `${found.length} of ${all.length}`}
          </li>
        </ul>
      )}
    </span>
  );
}

// ---- the value to compare with -----------------------------------------------------------------

const text = (v: unknown): string => (v === undefined ? '' : typeof v === 'string' ? v : JSON.stringify(v));

function parsed(raw: string, type: string): unknown {
  const one = (s: string): unknown => {
    if (type === 'string') return s;
    if (type === 'boolean') return s === 'yes' ? true : s === 'no' ? false : s;
    if (type === 'number' || type === 'integer') return s !== '' && Number.isFinite(Number(s)) ? Number(s) : s;
    try {
      return JSON.parse(s);
    } catch {
      return s;
    }
  };
  if (raw.trim() === '') return undefined;
  if (/^\s*[[{]/.test(raw)) return one(raw) as unknown;
  const parts = raw.split(',').map((s) => s.trim());
  return parts.length > 1 ? parts.filter((s) => s !== '').map(one) : one(parts[0]);
}

const PAIRS: Record<string, [string, string]> = { slice: ['sst', 'sd'], network: ['mcc', 'mnc'] };

export function ValueInput(props: { value: unknown; onChange: (v: unknown) => void; parameter?: Parameter; label: string }) {
  const { value, onChange, parameter, label } = props;
  const type = parameter?.type ?? 'any';
  const [raw, setRaw] = useState(Array.isArray(value) && value.every((v) => typeof v !== 'object') ? value.join(', ') : text(value));
  const pair = PAIRS[type];
  if (pair && !Array.isArray(value)) {
    const now = (value ?? {}) as Record<string, unknown>;
    const set = (key: string, entered: string) => {
      const next = { ...now, [key]: key === 'sst' && entered !== '' ? Number(entered) : entered };
      if (entered === '') delete next[key];
      onChange(Object.keys(next).length ? next : undefined);
    };
    return (
      <span>
        {pair.map((key) => (
          <input
            key={key}
            className="short"
            aria-label={`${label} ${key}`}
            placeholder={key.toUpperCase()}
            value={text(now[key])}
            onChange={(e) => set(key, e.target.value)}
          />
        ))}
      </span>
    );
  }
  if (type === 'boolean') {
    return (
      <select aria-label={label} value={text(value)} onChange={(e) => onChange(e.target.value === '' ? undefined : e.target.value === 'true')}>
        <option value="" />
        <option value="true">yes</option>
        <option value="false">no</option>
      </select>
    );
  }
  return (
    <>
      <input
        aria-label={label}
        value={raw}
        placeholder={parameter?.enum ? parameter.enum.slice(0, 3).join(', ') + ' ...' : 'several: a, b, c'}
        list={parameter?.enum ? `values-${parameter.name}` : undefined}
        onChange={(e) => {
          setRaw(e.target.value);
          onChange(parsed(e.target.value, type));
        }}
      />
      {parameter?.enum && (
        <datalist id={`values-${parameter.name}`}>
          {parameter.enum.map((v) => (
            <option key={v}>{v}</option>
          ))}
        </datalist>
      )}
    </>
  );
}
