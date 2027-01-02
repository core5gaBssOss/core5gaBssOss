// The business tables of the functions (ADR-1112): devices of the EIR, and so on. What a table holds,
// and the help of each field, comes from its declaration; this file draws any of them.

import { useCallback, useEffect, useState, type ReactNode } from 'react';

import { call, type ApiResult } from './api';

export interface TableColumn {
  name: string;
  title: string;
  type: 'text' | 'choice' | 'integer' | 'number' | 'boolean' | 'time';
  help: string;
  key?: boolean;
  required?: boolean;
  pattern?: string;
  values?: Record<string, string>;
  minimum?: number;
  maximum?: number;
}
export interface BusinessTable {
  function: string;
  name: string;
  title: string;
  help: string;
  spec: string;
  writer: 'operator' | 'function';
  columns: TableColumn[];
}
type Cell = string | number | boolean | null;
type Row = Record<string, Cell>;
interface Change {
  id: number;
  row_key: Row;
  row_before: Row | null;
  row_after: Row | null;
  changed_by: string;
  reason: string;
  changed_at: string;
}

const problem = (r: ApiResult) => String((r.body as { detail?: string } | null)?.detail ?? `HTTP ${r.status}`);
const when = (t: string) => new Date(t).toLocaleString();
const keyOf = (t: BusinessTable, row: Row): Row => Object.fromEntries(t.columns.filter((c) => c.key).map((c) => [c.name, row[c.name] ?? '']));

export function useBusinessTables(may: boolean): BusinessTable[] {
  const [all, setAll] = useState<BusinessTable[]>([]);
  useEffect(() => {
    if (may) void call('GET', '/api/tables').then((r) => r.ok && setAll((r.body as { tables?: BusinessTable[] }).tables ?? []));
  }, [may]);
  return all;
}

const shown = (c: TableColumn, v: Cell | undefined) => {
  if (v === null || v === undefined || v === '') return '-';
  if (c.type === 'choice') return c.values?.[String(v)] ?? String(v);
  if (c.type === 'boolean') return v ? 'Yes' : 'No';
  return c.type === 'time' ? when(String(v)) : String(v);
};

// What a text in a field or in a file means, or what is wrong with it.
export function cellOf(c: TableColumn, text: string): Cell | { wrong: string } {
  const t = text.trim();
  if (t === '') return c.required ? { wrong: `${c.title} is required` } : null;
  if (c.type === 'integer' || c.type === 'number') {
    const n = Number(t);
    if (!Number.isFinite(n) || (c.type === 'integer' && !Number.isInteger(n))) return { wrong: `${c.title} must be a number` };
    if ((c.minimum !== undefined && n < c.minimum) || (c.maximum !== undefined && n > c.maximum))
      return { wrong: `${c.title} must be from ${c.minimum ?? 'any'} to ${c.maximum ?? 'any'}` };
    return n;
  }
  if (c.type === 'boolean') {
    if (/^(yes|true)$/i.test(t)) return true;
    return /^(no|false)$/i.test(t) ? false : { wrong: `${c.title} must be yes or no` };
  }
  if (c.type === 'choice') {
    const found = Object.entries(c.values ?? {}).find(([v, title]) => v === t || title.toLowerCase() === t.toLowerCase());
    return found ? found[0] : { wrong: `${c.title} must be one of: ${Object.values(c.values ?? {}).join(', ')}` };
  }
  if (c.type === 'time') {
    const d = new Date(t);
    return Number.isNaN(d.getTime()) ? { wrong: `${c.title} must be a date and time` } : d.toISOString();
  }
  if (c.pattern && !new RegExp(`^(?:${c.pattern})$`).test(t)) return { wrong: `${c.title} does not have the right form` };
  return t;
}

function rowOf(t: BusinessTable, texts: Record<string, string>): { row: Row; wrong: string[] } {
  const row: Row = {};
  const wrong: string[] = [];
  for (const c of t.columns) {
    const v = cellOf(c, texts[c.name] ?? '');
    if (v !== null && typeof v === 'object') wrong.push(v.wrong);
    else row[c.name] = v;
  }
  return { row, wrong };
}

// A file with the names or titles of the columns in its first line, and commas, semicolons or tabs.
export function rowsOfFile(t: BusinessTable, text: string): { rows: Row[]; wrong: string[] } {
  const lines = text.replace(/^\uFEFF/, '').split(/\r?\n/).filter((l) => l.trim() !== '');
  const head = lines.shift() ?? '';
  const mark = ['\t', ';', ','].find((m) => head.includes(m)) ?? ',';
  const cells = (line: string) => {
    const out: string[] = [''];
    let quoted = false;
    for (let i = 0; i < line.length; i++) {
      if (line[i] === '"') {
        if (quoted && line[i + 1] === '"') out[out.length - 1] += line[i++];
        else quoted = !quoted;
      } else if (line[i] === mark && !quoted) out.push('');
      else out[out.length - 1] += line[i];
    }
    return out.map((c) => c.trim());
  };
  const names = cells(head).map((h) => t.columns.find((c) => c.name === h || c.title.toLowerCase() === h.toLowerCase())?.name ?? `?${h}`);
  const wrong = names.filter((n) => n.startsWith('?')).map((n) => `There is no column ${n.slice(1)}`);
  const rows: Row[] = [];
  if (wrong.length === 0)
    lines.forEach((line, i) => {
      const got = rowOf(t, Object.fromEntries(cells(line).map((v, n) => [names[n] ?? '?', v])));
      wrong.push(...got.wrong.map((w) => `Line ${i + 2}: ${w}`));
      rows.push(got.row);
    });
  return { rows, wrong };
}

const toField = (c: TableColumn, v: Cell | undefined) => {
  if (v === null || v === undefined) return '';
  if (c.type === 'boolean') return v ? 'yes' : 'no';
  if (c.type !== 'time') return String(v);
  const d = new Date(String(v));
  return new Date(d.getTime() - d.getTimezoneOffset() * 60_000).toISOString().slice(0, 16);
};

function Field({ c, value, fixed, onChange }: { c: TableColumn; value: string; fixed: boolean; onChange: (v: string) => void }) {
  let input: ReactNode;
  if (c.type === 'choice' || c.type === 'boolean') {
    const options: [string, string][] = c.type === 'boolean' ? [['yes', 'Yes'], ['no', 'No']] : Object.entries(c.values ?? {});
    input = (
      <select value={value} disabled={fixed} onChange={(e) => onChange(e.target.value)}>
        <option value="">{c.required ? 'Choose' : 'Not set'}</option>
        {options.map(([v, title]) => (
          <option key={v} value={v}>
            {title}
          </option>
        ))}
      </select>
    );
  } else {
    const type = c.type === 'time' ? 'datetime-local' : c.type === 'text' ? 'text' : 'number';
    input = (
      <input
        type={type}
        step={c.type === 'number' ? 'any' : undefined}
        min={c.minimum}
        max={c.maximum}
        value={value}
        disabled={fixed}
        onChange={(e) => onChange(e.target.value)}
      />
    );
  }
  return (
    <label className="field">
      <span>
        {c.title}
        {c.required && ' *'}
      </span>
      {input}
      <small className="note">{c.help}</small>
    </label>
  );
}

export function TableScreen({ table: t, canChange }: { table: BusinessTable; canChange: boolean }) {
  const at = `/api/tables/${encodeURIComponent(t.function)}/${encodeURIComponent(t.name)}`;
  const [find, setFind] = useState('');
  const [rows, setRows] = useState<Row[] | null>(null);
  const [more, setMore] = useState(false);
  const [error, setError] = useState<string[]>([]);
  const [said, setSaid] = useState('');
  const [texts, setTexts] = useState<Record<string, string> | null>(null); // the open form
  const [seen, setSeen] = useState<Row | null>(null); // the row in it; null: a new one
  const [reason, setReason] = useState('');
  const [file, setFile] = useState<{ name: string; rows: Row[] } | null>(null);
  const [changes, setChanges] = useState<Change[] | null>(null);
  const writable = canChange && t.writer === 'operator';
  // A column that no row uses only takes room; the form has all of them.
  const used = t.columns.filter((c) => c.key || c.required || rows?.some((r) => r[c.name] !== null && r[c.name] !== ''));

  const read = useCallback(
    async (text: string, after?: Row[]) => {
      const last = after?.[after.length - 1];
      const r = await call('POST', `${at}/rows`, { find: text, ...(last ? { after: keyOf(t, last) } : {}) });
      if (!r.ok) return setError([problem(r)]);
      const got = r.body as { rows: Row[]; more: boolean };
      setRows([...(after ?? []), ...got.rows]);
      setMore(got.more);
    },
    [at, t],
  );
  useEffect(() => void read(''), [read]);

  const send = async (body: Record<string, unknown>, done: string) => {
    if (!reason.trim()) return setError(['A reason is required. It stays with the change.']);
    const r = await call('POST', at, body, { 'x-oam-reason': encodeURIComponent(reason) });
    if (!r.ok) return setError([problem(r)]);
    setError([]);
    setSaid(done);
    setTexts(null);
    setFile(null);
    setReason('');
    setChanges(null);
    await read(find);
  };
  const save = () => {
    const { row, wrong } = rowOf(t, texts ?? {});
    if (wrong.length > 0) return setError(wrong);
    void send({ rows: [{ ...row, revision: seen?.revision ?? 0 }] }, 'Saved. The function has it after about two seconds.');
  };
  const edit = (row: Row | null) => {
    setError([]);
    setSaid('');
    setFile(null);
    setSeen(row);
    setTexts(Object.fromEntries(t.columns.map((c) => [c.name, toField(c, row?.[c.name])])));
  };
  const load = async (chosen: File | undefined) => {
    if (!chosen) return;
    const got = rowsOfFile(t, await chosen.text());
    setSaid('');
    setTexts(null);
    setError(got.wrong.slice(0, 10));
    setFile(got.wrong.length === 0 && got.rows.length > 0 ? { name: chosen.name, rows: got.rows } : null);
  };
  const why = (
    <label className="field">
      <span>Reason *</span>
      <input value={reason} maxLength={200} onChange={(e) => setReason(e.target.value)} />
    </label>
  );

  return (
    <section>
      <h2>{t.title}</h2>
      <p className="note">
        {t.help} <a href={`#/nf/${t.function}`}>{t.function.toUpperCase()}</a>, {t.spec}.
      </p>
      {t.writer === 'function' && <p className="note">The function writes these rows itself. You can only look at them.</p>}
      <form
        onSubmit={(e) => {
          e.preventDefault();
          void read(find);
        }}
      >
        <input type="search" aria-label={`Search in ${t.title}`} placeholder="Search" value={find} onChange={(e) => setFind(e.target.value)} />
        <button type="submit">Search</button>
        {writable && (
          <button type="button" onClick={() => edit(null)}>
            Add
          </button>
        )}
        {writable && (
          <label className="file">
            Read from a file (CSV) <input type="file" accept=".csv,.txt,text/csv" onChange={(e) => void load(e.target.files?.[0])} />
          </label>
        )}
      </form>
      {error.length > 0 && (
        <ul role="alert" className="error">
          {error.map((e) => (
            <li key={e}>{e}</li>
          ))}
        </ul>
      )}
      {said && <p role="status">{said}</p>}
      {file && (
        <fieldset>
          <legend>
            {file.rows.length} rows of {file.name}
          </legend>
          <p className="note">Rows that are there already get the new values. All rows are taken, or none.</p>
          {why}
          <button onClick={() => void send({ rows: file.rows }, `${file.rows.length} rows are saved.`)}>Save all</button>
          <button onClick={() => setFile(null)}>Cancel</button>
        </fieldset>
      )}
      {texts && (
        <fieldset>
          <legend>{seen ? 'Change' : 'Add'}</legend>
          {t.columns.map((c) => (
            <Field
              key={c.name}
              c={c}
              value={texts[c.name] ?? ''}
              fixed={seen !== null && !!c.key}
              onChange={(v) => setTexts({ ...texts, [c.name]: v })}
            />
          ))}
          {why}
          <button onClick={save}>Save</button>
          {seen && <button onClick={() => void send({ remove: [{ ...keyOf(t, seen), revision: seen.revision }] }, 'Deleted.')}>Delete</button>}
          <button onClick={() => setTexts(null)}>Cancel</button>
        </fieldset>
      )}
      {rows?.length === 0 && <p className="empty">{find ? 'No row has this text.' : 'There is no row yet.'}</p>}
      {rows && rows.length > 0 && (
        <div className="wide" tabIndex={0} role="region" aria-label={`Rows of ${t.title}`}>
          <table>
            <thead>
              <tr>
                {writable && <th />}
                {used.map((c) => (
                  <th key={c.name} title={c.help}>
                    {c.title}
                  </th>
                ))}
                <th>Changed</th>
              </tr>
            </thead>
            <tbody>
              {rows.map((row) => (
                <tr key={JSON.stringify(keyOf(t, row))}>
                  {writable && (
                    <td>
                      <button onClick={() => edit(row)}>Change</button>
                    </td>
                  )}
                  {used.map((c) => (
                    <td key={c.name}>{shown(c, row[c.name])}</td>
                  ))}
                  <td>
                    {when(String(row.changed_at))} {row.changed_by}
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
      {more && rows && <button onClick={() => void read(find, rows)}>Show more</button>}
      <details
        onToggle={(e) => {
          if ((e.target as HTMLDetailsElement).open && changes === null)
            void call('GET', `${at}/history`).then((r) => (r.ok ? setChanges((r.body as { changes: Change[] }).changes) : setError([problem(r)])));
        }}
      >
        <summary>Who changed what</summary>
        {changes?.length === 0 && <p className="empty">Nobody has changed a row.</p>}
        {changes && changes.length > 0 && (
          <table>
            <thead>
              <tr>
                <th>When</th>
                <th>Who</th>
                <th>Reason</th>
                <th>Row</th>
                <th>Before</th>
                <th>After</th>
              </tr>
            </thead>
            <tbody>
              {changes.map((h) => (
                <tr key={h.id}>
                  <td>{when(h.changed_at)}</td>
                  <td>{h.changed_by}</td>
                  <td>{h.reason}</td>
                  <td>{Object.values(h.row_key).filter((v) => v !== '').join(', ')}</td>
                  {[h.row_before, h.row_after].map((one, i) => (
                    <td key={i}>
                      {one
                        ? t.columns
                            .filter((c) => !c.key && one[c.name] !== null && one[c.name] !== '')
                            .map((c) => `${c.title}: ${shown(c, one[c.name])}`)
                            .join('; ')
                        : i === 0
                          ? 'New'
                          : 'Deleted'}
                    </td>
                  ))}
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </details>
    </section>
  );
}
