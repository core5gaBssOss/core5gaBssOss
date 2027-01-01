// What the menus are made of (ADR-1066): every function that has settings, the settings of each sorted into
// topics, its reference points, and the products that depend on it. All of it comes from the derived schemas and
// registers, so a new function or setting is in the menu without a change here.
import { humanise, type Schema } from './forms/uischema';
import pointsJson from './schemas/reference-points.json';
import templatesJson from './schemas/product-templates.json';

type Obj = Record<string, unknown>;

const nfSchemas = import.meta.glob('./schemas/nf-config/*.schema.json', { eager: true, import: 'default' }) as Record<string, Schema>;

export interface FunctionInfo {
  id: string;
  name: string;
  title: string;
  full: string; // as the standard writes it
  spec: string; // where it is specified
  group: string;
  schema: Schema;
}

export const isLi = (id: string) => id.startsWith('li-');
const LONG: Record<string, string> = {
  'balance-management': 'Balance management',
  'gba-bsf': 'BSF (GBA)',
  'hello-nf': 'Example NF',
  'mcp-server': 'MCP server',
  'node-config': 'Node configuration',
  'nwdaf-mtlf': 'NWDAF (MTLF)',
  'oam-gui-bff': 'Operator console',
  'oam-pm': 'Performance',
  'product-catalog': 'Product catalog',
  provisioning: 'Provisioning',
  'roaming-interconnect': 'Roaming agreements',
  'subscriber-management': 'Subscriber management',
  pcscf: 'P-CSCF',
  icscf: 'I-CSCF',
  scscf: 'S-CSCF',
  imsas: 'IMS AS',
  imsgwf: 'IMS-GWF',
  ddnmf: '5G DDNMF',
  eir: '5G-EIR',
};
export const nameOf = (id: string) => LONG[id] ?? id.toUpperCase();

const info = (id: string, schema: Schema, title?: string): FunctionInfo => ({
  id,
  name: nameOf(id),
  title: title ?? String(schema.description ?? ''),
  full: String((schema as Obj)['x-name'] ?? ''),
  spec: String((schema as Obj)['x-spec'] ?? ''),
  group: String((schema as Obj)['x-group'] ?? 'Other'),
  schema,
});
export const FUNCTIONS: FunctionInfo[] = Object.entries(nfSchemas)
  .flatMap(([path, schema]) => {
    const id = path.replace(/^.*\/(.*)\.schema\.json$/, '$1');
    // A second NWDAF with settings of its own (ADR-0517).
    return id === 'nwdaf' ? [info(id, schema), info('nwdaf-mtlf', schema, 'Network analytics: training')] : [info(id, schema)];
  })
  .sort((a, b) => a.name.localeCompare(b.name));

export const GROUPS = [
  'Core network',
  'Charging and business',
  'Voice and messages',
  'Analytics and data',
  'Exposure and verticals',
  'Wi-Fi and fixed access',
  'Lawful interception',
  'Management',
  'Other',
].filter((g) => FUNCTIONS.some((f) => f.group === g));

const KNOWN = new Map(FUNCTIONS.map((f) => [f.id, f]));
/** "Session Management Function, TS 23.501, TS 29.502" */
export const inFull = (id: string) => [KNOWN.get(id)?.full, KNOWN.get(id)?.spec].filter(Boolean).join(', ');
export const fullNameOf = (id: string) => KNOWN.get(id)?.full ?? '';

// ---- the settings of a function by topic ---------------------------------------------------------

export interface Topic {
  id: string;
  label: string;
  help?: string;
  keys: string[];
}

export const PRICE_PARAMETERS = 'told_parameters';

// The first one that fits wins. Only the place in the menu depends on this, never what a setting does.
const TOPICS: { id: string; label: string; help: string; fits: RegExp }[] = [
  {
    id: 'databases-and-state',
    label: 'Databases and state',
    help: 'Where the function keeps its data. Host and password of a database are changed under Databases.',
    fits: /^(redis|doris|cdr_(event|direct|batch|flush|outage|journal)|state_name|keep_)|database|_db_|storage|brokers|spool|store_/,
  },
  {
    id: 'security',
    label: 'Security and access',
    help: 'Who may call the function, and how the traffic is protected.',
    fits: /oauth2|security|certificate|_cert|^li_|^management$|callers|_keys?(_|$)|signed|secret|password|token|trust|consent|application_functions/,
  },
  {
    id: 'connections',
    label: 'Connections to other functions',
    help: 'The addresses of the functions that this one calls.',
    fits: /_base_urls?$|^sbi_alternatives$|_peers?$|_urls?$/,
  },
  {
    id: 'charging',
    label: 'Charging and prices',
    help: 'What is charged, and how.',
    fits: /charg|rating|credit|quota|settlement|grant|counter|product|strange_use|cdr|idempotency/,
  },
  {
    id: 'identity',
    label: 'Identity and addresses',
    help: 'How the function is called and where it listens.',
    fits: /^port$|^advertised_|_bind_|_port$|^managedNFProfile$|_name$|instance_id|plmn|^amf_(region|set|pointer)/,
  },
  {
    id: 'capacity',
    label: 'Capacity and timers',
    help: 'How much the function takes at a time, and how long it waits.',
    fits: /max|tps|workers|pool|timeout|_ms$|_seconds$|_minutes$|interval|_size$|lanes|retry|burst|bytes|_mtu/,
  },
];

/** A short name for a menu: the first part of the title of the setting, or its key. */
const shortTitle = (key: string, s: Schema) => {
  const title = String(s.title ?? '').split(/[;:(]/)[0].trim();
  return title.length > 4 && title.length <= 46 ? title : humanise(key);
};

export function topicsOf(schema: Schema): Topic[] {
  const properties = (schema.properties ?? {}) as Record<string, Schema>;
  const keys = Object.keys(properties).filter((k) => k !== PRICE_PARAMETERS && !properties[k]['x-ui-hidden']);
  const placed = new Map<string, string[]>();
  const own: Topic[] = [];
  const rest: string[] = [];
  for (const k of keys) {
    const topic = TOPICS.find((t) => t.fits.test(k));
    if (topic) placed.set(topic.id, [...(placed.get(topic.id) ?? []), k]);
    else if (properties[k].type === 'object' || (properties[k].type === 'array' && (properties[k].items as Schema | undefined)?.type === 'object'))
      own.push({ id: k, label: shortTitle(k, properties[k]), help: properties[k].title, keys: [k] });
    else rest.push(k);
  }
  const order = ['identity', 'connections', 'charging', 'security', 'databases-and-state', 'capacity'];
  return [
    ...(rest.length ? [{ id: 'behaviour', label: 'Behaviour', help: 'How the function does its work.', keys: rest }] : []),
    ...own,
    ...order.flatMap((id) => {
      const t = TOPICS.find((x) => x.id === id)!;
      return placed.has(id) ? [{ id, label: t.label, help: t.help, keys: placed.get(id)! }] : [];
    }),
  ];
}

// A title of the schema is an explanation here: the form shows it under the field.
function explained(s: Schema): Schema {
  const out = { ...s } as Schema & Obj;
  if (s.title && !s.description) out.description = s.title;
  if (s.properties) out.properties = Object.fromEntries(Object.entries(s.properties).map(([k, v]) => [k, explained(v as Schema)]));
  if (s.items && !Array.isArray(s.items)) out.items = explained(s.items as Schema);
  return out as Schema;
}

/** The schema of a few settings. The form still gets all of the data, so the others stay as they are. */
export function schemaFor(schema: Schema, keys: string[]): Schema {
  const properties = (schema.properties ?? {}) as Record<string, Schema>;
  return {
    type: 'object',
    properties: Object.fromEntries(keys.filter((k) => properties[k]).map((k) => [k, explained(properties[k])])),
    required: ((schema.required ?? []) as string[]).filter((k) => keys.includes(k)),
  } as Schema;
}

// ---- reference points ----------------------------------------------------------------------------

export interface Point {
  id: string;
  between: string;
  protocol: string;
  spec: string;
  note?: string;
  settings?: Record<string, string[]>;
}
export const POINTS = pointsJson as unknown as Point[];
export const pointsOf = (id: string) => {
  const wanted = id === 'nwdaf-mtlf' ? 'nwdaf' : id;
  const written = nameOf(wanted).replace(/[^A-Za-z0-9-]/g, '');
  return POINTS.filter(
    (p) => p.settings?.[wanted] || p.between.split(/[^A-Za-z0-9-]+/).some((w) => w === written || w.toLowerCase() === wanted),
  );
};

// ---- products ------------------------------------------------------------------------------------

export interface Service {
  ratingGroup: number;
  title: string;
  functions: string[];
}
export interface Template {
  group: string;
  number?: number;
  name: string;
  idea?: string;
  product?: Obj;
  purse?: Obj;
  members?: number;
  memberLimits?: Obj;
}
export const SERVICES = templatesJson.services as Service[];
export const TEMPLATES = templatesJson.templates as unknown as Template[];

/** These four handle every product, whatever it sells. */
const EVERY: Record<string, string> = {
  chf: 'The CHF works out the price of every product.',
  'product-catalog': 'The catalog keeps every product and its prices.',
  'balance-management': 'The balances of every product are kept here.',
  provisioning: 'Every sale of a product goes through here.',
};
export const handlesEvery = (id: string) => EVERY[id];
export const servicesOf = (id: string) => SERVICES.filter((s) => s.functions.includes(id));

/** Why a product is on the page of a function: a service it carries, or a fact that it tells. */
export function dependsOn(product: Obj, id: string, facts: string[]): string[] {
  const out = new Set<string>();
  const groups = new Set(((product.prices ?? []) as Obj[]).flatMap((p) => (p.services ?? []) as number[]));
  for (const s of servicesOf(id)) if (groups.has(s.ratingGroup)) out.add(s.title);
  const text = JSON.stringify(product);
  for (const f of facts) if (text.includes(`"fact":"${f}"`) || text.includes(`"parameter":"fact.${f}"`)) out.add(`price depends on ${f}`);
  return [...out];
}
