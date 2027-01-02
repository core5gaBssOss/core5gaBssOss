// UI-schema generation from the derived JSON Schemas (ADR-0421). Layout only: every Control's
// scope points at a property that exists in the schema, so the UI can never add a field. We
// generate our own rather than using JSON Forms' default generator because the default one
// (a) emits bare Controls for nested objects, which the vanilla renderer set cannot render, and
// (b) silently drops untyped properties (the DTO's `nlohmann::json` fields), which would make a
// real TMF620 field invisible without saying so.

import type { ControlElement, GroupLayout, JsonSchema7, UISchemaElement, VerticalLayout } from '@jsonforms/core';

export type Schema = JsonSchema7 & {
  'x-ui-hidden'?: boolean;
  'x-ascending'?: string;
  'x-unique'?: string;
  'x-locked'?: string;
  'x-told'?: 'operation' | 'parameter' | 'subject';
};

/** The value schema of a map (an object whose keys the operator chooses), or undefined. */
export const mapValue = (s: Schema): Schema | undefined =>
  s.type === 'object' && !s.properties && typeof s.additionalProperties === 'object'
    ? (s.additionalProperties as Schema)
    : undefined;

const encode = (k: string) => k.replace(/~/g, '~0').replace(/\//g, '~1');

// Also one that is a value or an object, as each likes (the SEPP's apiSignature): no field fits both.
const eitherWay = (s: Schema) => new Set((s.oneOf ?? []).map((o) => (o as Schema).type)).size > 1;
export const isUntyped = (s: Schema): boolean => s.type === undefined && !s.enum && (!s.oneOf || eitherWay(s));

const ACRONYMS = new Set(
  ('nrf amf smf upf pcf udm udr ausf nssf nef scp sepp chf bsf nwdaf udsf easdf eir nsacf nssaaf lmf gmlc hss ucmf tsctsf aanf ees ecs adaes seal mbsmf mbstf mbsf adrf dccf mfaf ' +
    'url urls uri tls sbi ngap nas pfcp sip gtp ims plmn plmns tac tacs sst sd dnn dnns id ids ip ipv4 ipv6 tps ttl cdr cdrs li sms smsf mms ai cap db ue ues ' +
    'api af afs aiot uss uas qos sqn suci supi gpsi imei msisdn opc fqdn http n3 n4 n6 n26 mtu dns ma pdu iam oidc poi ne nf nfs supis gpsis').split(' '),
);
const ownWriting: Record<string, string> = { ipv4: 'IPv4', ipv6: 'IPv6', oauth2: 'OAuth2', ids: 'IDs', urls: 'URLs', plmns: 'PLMNs', dnns: 'DNNs', cdrs: 'CDRs', ues: 'UEs', tacs: 'TACs', afs: 'AFs' };
/** A key as a person writes it: "nrf_base_url" is "NRF base URL". */
export const humanise = (k: string) =>
  k
    .replace(/_/g, ' ')
    .replace(/([a-z0-9])([A-Z])/g, '$1 $2')
    .split(' ')
    .map((w) => ownWriting[w] ?? (ACRONYMS.has(w) ? w.toUpperCase() : w))
    .join(' ')
    .replace(/^[a-z]/, (c) => c.toUpperCase());

// Primitives first, then nested objects and arrays, so the common fields sit at the top.
const complex = (s: Schema) => s.type === 'object' || s.type === 'array' || isUntyped(s);

export function controlFor(key: string, s: Schema, label = humanise(key)): ControlElement {
  const c: ControlElement = { type: 'Control', scope: `#/properties/${encode(key)}`, label };
  if (s.type === 'array' && s.items && (s.items as Schema).type === 'object') {
    // Array items render through this detail layout (ArrayControlRenderer honours options.detail).
    c.options = { detail: layoutFor(s.items as Schema) };
  }
  if (s['x-locked']) {
    c.label = `${label} (${s['x-locked']})`;
    c.options = { ...(c.options ?? {}), readonly: true };
  }
  if (isUntyped(s)) {
    c.options = { ...(c.options ?? {}), json: true };
  }
  return c;
}

export function layoutFor(s: Schema, label?: string): VerticalLayout | GroupLayout {
  const props = Object.entries((s.properties ?? {}) as Record<string, Schema>).filter(
    ([, p]) => !p['x-ui-hidden'],
  );
  const ordered = [...props.filter(([, p]) => !complex(p)), ...props.filter(([, p]) => complex(p))];
  const elements: UISchemaElement[] = ordered.map(([k, p]) => controlFor(k, p));
  return label ? { type: 'Group', label, elements } : { type: 'VerticalLayout', elements };
}
