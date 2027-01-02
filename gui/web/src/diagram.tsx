// Small block diagrams (ADR-1069): the whole system on the overview, and the neighbours of a function on its page.
// The blocks come from the same lists as the menu, so a new function is in them without a change here.
import { FUNCTIONS, fullNameOf, GROUPS, inFull, nameOf, pointsOf, type FunctionInfo } from './menus';
import { stateText, type State } from './nodes';

type States = Map<string, State>;
interface Block {
  name: string;
  about: string;
  column: number;
  row: number;
  rows?: number;
  ids?: string[];
  group?: string;
  outside?: boolean;
}

const BLOCKS: Block[] = [
  { name: 'Applications', about: 'of partners', column: 0, row: 0, outside: true },
  { name: 'Exposure and verticals', about: 'APIs, edge, drones, vehicles', column: 1, row: 0, group: 'Exposure and verticals' },
  { name: 'Analytics and data', about: 'what the network learns', column: 2, row: 0, group: 'Analytics and data' },
  { name: 'Management and lookup', about: 'who is there, settings, console', column: 3, row: 0, group: 'Management' },
  { name: 'Phones and radio', about: 'and devices', column: 0, row: 1, outside: true },
  { name: 'Access and sessions', about: 'registration, data, slices', column: 1, row: 1, rows: 2, ids: ['amf', 'smf', 'upf', 'nssf', 'nsacf', 'nssaaf', 'easdf'] },
  { name: 'Policy', about: 'speed and quality', column: 2, row: 1, ids: ['pcf', 'bsf'] },
  { name: 'Charging', about: 'prices, grants, records', column: 3, row: 1, ids: ['chf'] },
  { name: 'Partner networks', about: 'roaming', column: 4, row: 1, outside: true },
  { name: 'Internet', about: 'and own networks', column: 0, row: 2, outside: true },
  { name: 'Customer data', about: 'SIM check and profiles', column: 2, row: 2, ids: ['udm', 'udr', 'ausf', 'eir', 'hss', 'aanf'] },
  { name: 'Products and customers', about: 'catalog, balances, orders', column: 3, row: 2, group: 'Charging and business' },
  { name: 'Shops and billing', about: 'TM Forum APIs', column: 4, row: 2, outside: true },
  { name: 'Wi-Fi and fixed access', about: 'the other ways in', column: 1, row: 3, group: 'Wi-Fi and fixed access' },
  { name: 'Voice and messages', about: 'calls, SMS, pictures', column: 2, row: 3, group: 'Voice and messages' },
  { name: 'Lawful interception', about: 'its own engineers only', column: 3, row: 3, group: 'Lawful interception' },
];
const W = [146, 196, 196, 196, 146];
const GAP = 58;
const H = 58;
const V = 40;
const left = (c: number) => W.slice(0, c).reduce((n, w) => n + w + GAP, 0) + 2;
const above = (r: number) => r * (H + V) + 2;
const WIDTH = left(5) - GAP;
const RANK: State[] = ['down', 'attention', 'running', 'never'];

/** The functions of each block: the named ones, then the rest of a group; what nobody names is in the directory. */
function members(list: FunctionInfo[]): Map<Block, string[]> {
  const named = new Set(BLOCKS.flatMap((b) => b.ids ?? []));
  const grouped = new Set(BLOCKS.flatMap((b) => b.group ?? []));
  return new Map(
    BLOCKS.map((b) => [
      b,
      list
        .filter((f) => b.ids?.includes(f.id) || (!named.has(f.id) && b.group !== undefined && (f.group === b.group || (b.group === 'Management' && !grouped.has(f.group)))))
        .map((f) => f.id),
    ]),
  );
}

function Link({ d, label, at }: { d: string; label: string; at: [number, number] }) {
  return (
    <>
      <path className="wire" d={d} />
      <text className="point" x={at[0]} y={at[1]} textAnchor="middle">
        {label}
      </text>
    </>
  );
}

export function SystemDiagram({ states, stores }: { states: States; stores: { good: number; all: number } }) {
  const list = FUNCTIONS.filter((f) => states.has(f.id));
  const inside = members(list);
  const middle = (r: number) => above(r) + H / 2;
  const across = (c: number, r: number, label: string) => (
    <Link d={`M${left(c) + W[c]} ${middle(r)}H${left(c + 1)}`} label={label} at={[left(c + 1) - GAP / 2, middle(r) - 6]} />
  );
  const down = (c: number, r: number, label: string, up = 0) => {
    const x = left(c) + W[c] / 2;
    return <Link d={`M${x} ${above(r) + H}V${above(r + 1)}`} label={label} at={[x + 8 + label.length * 3.4, above(r + 1) - V / 2 + 4 - up]} />;
  };
  const lane = above(2) - V / 2;
  const foot = above(4);
  return (
    <div className="scroll">
      <svg className="blocks" viewBox={`0 0 ${WIDTH + 4} ${foot + 40}`} role="group" aria-label="The systems and how they are connected">
        {across(0, 0, 'N33')}
        {across(0, 1, 'N1 N2')}
        {across(0, 2, 'N6')}
        {across(1, 1, 'N7 N15')}
        {across(1, 2, 'N8 N12')}
        {across(2, 1, 'N28')}
        {across(3, 1, 'N47')}
        {across(3, 2, 'TMF')}
        {down(1, 0, 'N29 N51')}
        {down(2, 0, 'N23')}
        {down(2, 1, 'N36', 9)}
        {down(3, 1, 'prices')}
        {down(1, 2, 'N2 N3')}
        {down(2, 2, 'N70')}
        <Link d={`M${left(1) + W[1]} ${lane}H${left(3) + 34}V${above(1) + H}`} label="N40" at={[left(3) - GAP / 2, lane - 5]} />
        {BLOCKS.filter((b) => b.outside || (inside.get(b) ?? []).length > 0).map((b) => {
          const ids = inside.get(b) ?? [];
          const x = left(b.column);
          const y = above(b.row);
          const height = (b.rows ?? 1) * H + ((b.rows ?? 1) - 1) * V;
          const all = ids.map((i) => states.get(i)!);
          const state = RANK.find((s) => all.includes(s)) ?? 'never';
          const bad = all.filter((s) => s === 'down' || s === 'attention').length;
          const short = ids.map(nameOf);
          const text = b.outside ? b.about : bad > 0 ? `${bad} of ${all.length} to check` : `${all.filter((s) => s === 'running').length} of ${all.length} running`;
          const body = (
            <>
              <title>{b.outside ? `${b.name}, outside of this system` : `${b.name}:\n${ids.map((i) => `${nameOf(i)}: ${inFull(i)}`).join('\n')}`}</title>
              <rect x={x} y={y} width={W[b.column]} height={height} rx={9} />
              {!b.outside && <rect className={`edge ${state}`} x={x} y={y + 8} width={4} height={height - 16} rx={2} />}
              <text className="name" x={x + 14} y={y + 24}>
                {b.name}
              </text>
              <text x={x + 14} y={y + 43}>
                {text}
              </text>
              {(b.rows ?? 1) > 1 &&
                Array.from({ length: Math.ceil(short.length / 3) }, (_, i) => (
                  <text key={i} x={x + 14} y={y + 76 + i * 19}>
                    {short.slice(3 * i, 3 * i + 3).join('  ')}
                  </text>
                ))}
            </>
          );
          if (b.outside) return <g key={b.name} className="outside">{body}</g>;
          const to = ids.length === 1 ? `#/nf/${ids[0]}` : `#/functions/${encodeURIComponent(b.group && GROUPS.includes(b.group) ? b.group : 'Core network')}`;
          return (
            <a key={b.name} href={to} aria-label={`${b.name}, ${text}`}>
              {body}
            </a>
          );
        })}
        <a href="#/databases" aria-label={`Databases and event bus, ${stores.good} of ${stores.all} connections answer`}>
          <rect x={left(1)} y={foot} width={left(3) + W[3] - left(1)} height={34} rx={9} />
          <rect className={`edge ${stores.good < stores.all ? 'attention' : 'running'}`} x={left(1)} y={foot + 7} width={4} height={20} rx={2} />
          <text className="name" x={left(1) + 14} y={foot + 22}>
            Databases and event bus
          </text>
          <text x={left(3) + W[3] - 14} y={foot + 22} textAnchor="end">
            {stores.good} of {stores.all} connections answer
          </text>
        </a>
      </svg>
    </div>
  );
}

const OUTSIDE: Record<string, string> = {
  UE: 'User Equipment, the phone',
  '(R)AN': 'Radio Access Network',
  DN: 'Data Network',
  AF: 'Application Function',
  'AF / TSN AF': 'Application Function',
  MME: 'Mobility Management Entity of 4G',
};

interface Neighbour {
  name: string;
  id?: string;
  points: string[];
}

const plain = (s: string) => s.toLowerCase().replace(/[^a-z0-9]/g, '');
const byName = new Map(FUNCTIONS.flatMap((f) => [[plain(f.name), f.id], [plain(f.id), f.id]] as [string, string][]));
/** "H-CHF" is a CHF, "PSA UPF" a UPF, "Any NF" nobody in particular. */
const idOf = (name: string) => byName.get(plain(name)) ?? byName.get(plain(name.replace(/^(H|V|I|I\/V|PSA)[- ]/, '')));

/** Who is at the other end: by the reference points, then by the addresses in its settings. */
export function neighboursOf(id: string, schema: { properties?: unknown }): Neighbour[] {
  const own = id === 'nwdaf-mtlf' ? 'nwdaf' : id;
  const found = new Map<string, Neighbour>();
  const add = (name: string, other: string | undefined, point: string) => {
    const key = other ?? name;
    const one = found.get(key) ?? { name, id: other, points: [] };
    if (point && !one.points.includes(point)) one.points.push(point);
    found.set(key, one);
  };
  for (const p of pointsOf(id)) {
    const ends = p.between.split('↔').map((s) => s.trim());
    const mine = ends.findIndex((e) => idOf(e) === own);
    const other = ends[mine < 0 ? 0 : 1 - mine] ?? '';
    const to = idOf(other);
    add(to === own ? `another ${nameOf(own)}` : to ? nameOf(to) : other, to === own ? undefined : to, p.id);
  }
  for (const key of Object.keys((schema.properties ?? {}) as object)) {
    const to = /^(.+)_(base_url|api_root)$/.exec(key)?.[1].replaceAll('_', '-');
    const other = to && byName.get(plain(to));
    if (other && other !== own) add(nameOf(other), other, '');
  }
  return [...found.values()];
}

export function NeighbourDiagram({ id, schema, states }: { id: string; schema: { properties?: unknown }; states: States }) {
  const all = neighboursOf(id, schema).filter((n) => !n.id || states.size === 0 || states.has(n.id));
  if (all.length === 0) return null;
  const half = Math.ceil(all.length / 2);
  const sides = [all.slice(0, half), all.slice(half)];
  const step = 46;
  const height = Math.max(half * step, 70) + 4;
  const box = { w: 286, h: 38 };
  const width = 1000;
  const mid = { x: width / 2 - 75, w: 150, h: 62, y: height / 2 - 31 };
  return (
    <div className="scroll">
      <svg className="blocks" viewBox={`0 0 ${width} ${height}`} role="group" aria-label={`${nameOf(id)} and the systems next to it`}>
        {sides.flatMap((side, s) =>
          side.map((n, i) => {
            const y = height / 2 + (i - (side.length - 1) / 2) * step;
            const x = s === 0 ? 2 : width - box.w - 2;
            const from = s === 0 ? x + box.w : x;
            const to = s === 0 ? mid.x : mid.x + mid.w;
            const end = height / 2 + (side.length > 1 ? ((i / (side.length - 1)) * 2 - 1) * 22 : 0);
            const turn = to + (from - to) * 0.28;
            const state = n.id ? states.get(n.id) : undefined;
            const full = n.id ? fullNameOf(n.id) : (OUTSIDE[n.name] ?? '');
            const label = n.points.slice(0, 4).join(' ') + (n.points.length > 4 ? ' ...' : '');
            const body = (
              <>
                <title>{`${n.name}${n.id ? ` (${inFull(n.id)})` : ''}${n.points.length ? `: ${n.points.join(', ')}` : ': by its address in the settings'}${state ? `. ${stateText[state]}` : ''}`}</title>
                <rect x={x} y={y - box.h / 2} width={box.w} height={box.h} rx={7} />
                {state && <rect className={`edge ${state}`} x={x} y={y - 9} width={4} height={18} rx={2} />}
                <text className="name" x={x + 14} y={full ? y - 3 : y + 4}>
                  {n.name}
                </text>
                {full && (
                  <text className="point" x={x + 14} y={y + 12}>
                    {full.length > 46 ? `${full.slice(0, 44)}...` : full}
                  </text>
                )}
              </>
            );
            return (
              <g key={n.name}>
                <path className="wire" d={`M${from} ${y}H${turn}L${to} ${end}`} />
                <text className="point" x={s === 0 ? from + 8 : from - 8} y={y - 5} textAnchor={s === 0 ? 'start' : 'end'}>
                  {label}
                </text>
                {n.id ? (
                  <a href={`#/nf/${n.id}`} aria-label={`${n.name}, ${n.points.join(' ')}`}>
                    {body}
                  </a>
                ) : (
                  <g className="outside">{body}</g>
                )}
              </g>
            );
          }),
        )}
        <g className="centre">
          <rect x={mid.x} y={mid.y} width={mid.w} height={mid.h} rx={10} />
          <text className="name" x={width / 2} y={height / 2 + 5} textAnchor="middle">
            {nameOf(id)}
          </text>
        </g>
      </svg>
    </div>
  );
}
