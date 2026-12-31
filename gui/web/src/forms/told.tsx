// The fields of a rule of `told_parameters` (ADR-1051): what the function can do and what is in it is offered while I type, one
// level at a time. Something else can be typed too; the function has the last word when it takes the setting.

import type { CellProps } from '@jsonforms/core';
import { useJsonForms } from '@jsonforms/react';
import { createContext, useContext, useEffect, useState } from 'react';

type Members = Record<string, string | null>; // of a type: null is a value, else the type of what is in it
interface Operation {
  path?: string[];
  query?: string[];
  request?: string;
  response?: string;
  message?: string;
}
export interface Known {
  functions: Record<string, Record<string, Operation>>;
  types: Record<string, Members>;
}

let loading: Promise<Known> | undefined;
const load = () => (loading ??= import('../schemas/told-parameters.json').then((m) => m.default as unknown as Known));

/** The network function whose settings the form shows. */
export const FunctionName = createContext('');

const BODIES = ['request', 'response', 'message'] as const;

/** What can come next after `text`: whole sources, or the members one level below. */
export function offered(known: Known, operation: Operation | undefined, text: string): string[] {
  if (!operation) return [];
  const out: string[] = [];
  for (const body of BODIES) {
    let type: string | null | undefined = operation[body];
    if (!type) continue;
    const typed = text.startsWith(`${body}:/`) ? text.slice(body.length + 2).split('/').slice(0, -1) : [];
    let at = `${body}:`;
    for (const part of typed) {
      const members: Members = (type && known.types[type]) || {};
      type = members[part] ?? members['{key}'];
      if (!type) break;
      at += `/${part}`;
    }
    if (type) out.push(...Object.entries(known.types[type] ?? {}).map(([name, inside]) => `${at}/${name}${inside ? '/' : ''}`));
  }
  out.push(...(operation.path ?? []).map((name) => `path:${name}`), ...(operation.query ?? []).map((name) => `query:${name}`));
  return out;
}

const sibling = (data: unknown, path: string): string => {
  const parent = path.split('.').slice(0, -1).reduce<unknown>((at, key) => (at as Record<string, unknown> | undefined)?.[key], data);
  const operation = (parent as { operation?: unknown } | undefined)?.operation;
  return typeof operation === 'string' ? operation : '';
};

export function ToldCell({ data, id, enabled, path, schema, handleChange }: CellProps) {
  const kind = (schema as { 'x-told'?: string })['x-told'];
  const name = useContext(FunctionName);
  const form = useJsonForms().core?.data as unknown;
  const [known, setKnown] = useState<Known | null>(null);
  useEffect(() => void load().then(setKnown), []);
  const text = (data as string | undefined) ?? '';
  const operations = known?.functions[name] ?? {};
  const chosen = sibling(form, path);
  let options = kind === 'operation' ? Object.keys(operations) : known ? offered(known, operations[chosen], text) : [];
  if (kind === 'subject') options = [...(operations[chosen]?.message ? ['ue'] : []), 'network', ...options];
  return (
    <>
      <input
        type="text"
        id={id}
        list={`${id}-offered`}
        value={text}
        disabled={!enabled}
        autoComplete="off"
        spellCheck={false}
        onChange={(e) => handleChange(path, e.target.value === '' ? undefined : e.target.value)}
      />
      <datalist id={`${id}-offered`}>
        {options.map((one) => (
          <option key={one} value={one} />
        ))}
      </datalist>
      {text.endsWith('/') && kind !== 'operation' && <small>Choose or type what is in it.</small>}
    </>
  );
}
