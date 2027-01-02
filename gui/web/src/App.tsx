// The operator console (ADR-0420, ADR-1066): who am I, then a menu of what my permissions allow. Hiding an entry
// is a convenience -- the BFF authorizes and audits every call regardless. The address holds the page, so
// back, forward and a link to one setting work.
import { useCallback, useEffect, useState } from 'react';

import { call, type Me } from './api';
import { Brand, Icon, ThemeChoice, Version } from './brand';
import { ChargingScreen } from './charging';
import { FunctionScreen } from './functions';
import { FUNCTIONS, GROUPS, isLi, nameOf } from './menus';
import { stateOf } from './nodes';
import { DatabasesScreen } from './load';
import { FunctionsScreen, OverviewScreen, PointsScreen, useNetwork } from './overview';
import { ProductsScreen, PursesScreen, type ProductsView } from './products';
import { TableScreen, useBusinessTables } from './tables';
import { ApprovalsScreen, CatalogScreen, CompanyLimitsScreen, ConsentScreen, OnboardingScreen, SubscriberScreen } from './screens';

const parts = () => window.location.hash.replace(/^#\/?/, '').split('/').map(decodeURIComponent);

function useRoute() {
  const [route, setRoute] = useState(parts);
  useEffect(() => {
    const now = () => {
      setRoute((before) => {
        const next = parts();
        if (next[0] !== before[0] || next[1] !== before[1]) window.scrollTo(0, 0);
        return next;
      });
    };
    window.addEventListener('hashchange', now);
    return () => window.removeEventListener('hashchange', now);
  }, []);
  return route;
}

export function App() {
  const [me, setMe] = useState<Me | null | 'anonymous'>(null);
  useEffect(() => {
    void call('GET', '/api/me').then((r) => setMe(r.ok ? (r.body as Me) : 'anonymous'));
  }, []);
  if (me === null) return <p className="loading">Loading...</p>;
  if (me === 'anonymous') {
    return (
      <main className="login">
        <div className="panel">
          <Brand large />
          <h1>Operator console</h1>
          <p>Sign in with your operator account. Multi-factor authentication is required.</p>
          <a className="button primary" href="/auth/login">
            Sign in
          </a>
          <Version />
        </div>
      </main>
    );
  }
  return <Console me={me} />;
}

type Entry = [path: string, label: string, allowed: boolean];

function Console({ me }: { me: Me }) {
  const has = useCallback((p: string) => me.permissions.includes(p), [me]);
  const [area, second = '', third = '', fourth = ''] = useRoute();
  const [open, setOpen] = useState<Record<string, boolean>>({});
  const [search, setSearch] = useState('');
  const [menu, setMenu] = useState(false); // on a narrow screen
  const [draft, setDraft] = useState<Record<string, unknown> | null>(null);
  const taken = useCallback(() => setDraft(null), []);
  const network = useNetwork(has('node_status:read'));
  const tables = useBusinessTables(has('function_table:read'));
  const states = new Map((network.view?.nodes ?? []).map((n) => [n.node, stateOf(n)]));

  // The group of a function that I opened stays open when I go on.
  const group = area === 'nf' ? FUNCTIONS.find((f) => f.id === second)?.group : undefined;
  useEffect(() => {
    if (group) setOpen((o) => ({ ...o, [group]: true }));
  }, [group]);

  const seesStatus = has('node_status:read');
  const seesProducts = has('product_offering:read') && has('product_offering_price:read');
  const mayPropose = has('product_offering:create') && has('product_offering_price:create');
  const seesFunction = (id: string) => (isLi(id) ? has('li_config:read') : seesStatus || has('nf_config:read'));
  const functions = FUNCTIONS.filter((f) => seesFunction(f.id));
  const approves = me.permissions.some(
    (p) => p.endsWith('_approval:decide') || p.endsWith(':change') || p.endsWith('_restart:request') || p === 'product_offering:create',
  );

  const areas: { icon: string; label: string; entries: Entry[] }[] = [
    { icon: 'overview', label: 'Monitoring', entries: [
      ['overview', 'Network overview', seesStatus],
      ['databases', 'Databases and event bus', has('nf_config:read')],
    ] },
    {
      icon: 'functions',
      label: 'Network functions',
      entries: [
        ['functions', 'All network functions', functions.length > 0],
        ['points', 'Reference points', functions.length > 0],
      ],
    },
    {
      icon: 'functions',
      label: 'Network data',
      entries: tables.map((t): Entry => [`data/${t.function}/${t.name}`, t.title, true]),
    },
    {
      icon: 'products',
      label: 'Products and prices',
      entries: [
        ['products', 'Products', seesProducts],
        ['products/ready', 'Ready products', seesProducts],
        ['products/new', 'New product', seesProducts && mayPropose],
        ['purses', 'Purses', has('purse:manage')],
        ['charging', 'What prices depend on', has('charging_fact:read')],
        ['catalog', 'TM Forum catalog', has('product_offering:read')],
      ],
    },
    {
      icon: 'customers',
      label: 'Customers',
      entries: [
        ['onboarding', 'Onboarding', has('customer_order:create') || has('customer_order:read')],
        ['company', 'Company limits', has('company_limit:manage')],
        ['consent', 'Customer consent', has('customer_consent:manage')],
        ['subscriber', 'Subscriber data', has('subscriber_data:read')],
      ],
    },
    { icon: 'approvals', label: 'Control', entries: [['approvals', 'Approvals', approves]] },
  ];
  const allowed = areas.flatMap((a) => a.entries).filter(([, , ok]) => ok);
  const here = area === 'nf' ? 'functions' : area || (allowed[0]?.[0] ?? '');
  const path = area === 'products' && second ? `products/${second}` : area === 'data' ? `data/${second}/${third}` : here;
  const wanted = search.trim().toLowerCase();
  const fits = (...text: string[]) => wanted === '' || text.join(' ').toLowerCase().includes(wanted);
  const may = (id: string) => allowed.some(([p]) => p === id);

  const logout = async () => {
    const r = await call('POST', '/auth/logout', {});
    const url = (r.body as { logoutUrl?: string } | null)?.logoutUrl;
    window.location.href = url || '/';
  };

  return (
    <div className={menu ? 'console menu-open' : 'console'}>
      <a className="skip" href="#main">
        Go to the page
      </a>
      <aside className="sidebar">
        <a href="#/" className="home">
          <Brand />
        </a>
        <input type="search" aria-label="Search the menu" placeholder="Search the menu" value={search} onChange={(e) => setSearch(e.target.value)} />
        <nav aria-label="Main menu" onClick={(e) => (e.target as HTMLElement).closest('a') && setMenu(false)}>
          {areas.map(({ icon, label, entries }) => {
            const shown = entries.filter(([, l, ok]) => ok && fits(l, label));
            const tree = label === 'Network functions' ? GROUPS.map((g) => ({ g, list: functions.filter((f) => f.group === g && fits(f.id, f.name, f.title, f.full, f.spec, g)) })).filter((x) => x.list.length > 0) : [];
            if (shown.length === 0 && tree.length === 0) return null;
            return (
              <div key={label} className="area">
                <h2>
                  <Icon name={icon} />
                  {label}
                </h2>
                {shown.map(([to, l]) => (
                  <a key={to} href={`#/${to}`} className={path === to && area !== 'nf' && !(to === 'functions' && second) ? 'active' : ''}>
                    {l}
                  </a>
                ))}
                {tree.map(({ g, list }) => {
                  const isOpen = wanted !== '' || (open[g] ?? false);
                  const bad = list.filter((f) => ['down', 'attention'].includes(states.get(f.id) ?? '')).length;
                  return (
                    <div key={g}>
                      <button className="group" aria-expanded={isOpen} onClick={() => setOpen({ ...open, [g]: !isOpen })}>
                        <span>{g}</span>
                        {bad > 0 && (
                          <b className="bad" title={`${bad} need attention`}>
                            {bad}
                          </b>
                        )}
                        <small>{list.length}</small>
                      </button>
                      {isOpen &&
                        list.map((f) => (
                          <a
                            key={f.id}
                            href={`#/nf/${f.id}`}
                            className={area === 'nf' && second === f.id ? 'nf active' : 'nf'}
                            title={`${f.full}${f.spec ? `, ${f.spec}` : ''}`}
                          >
                            <i className={`dot ${states.get(f.id) ?? 'unknown'}`} />
                            <span>{f.name}</span>
                            <small>{f.title}</small>
                          </a>
                        ))}
                    </div>
                  );
                })}
              </div>
            );
          })}
        </nav>
      </aside>
      <div className="body">
        <header className="topbar">
          <button className="open-menu" aria-label="Menu" onClick={() => setMenu(!menu)}>
            <Icon name="menu" />
          </button>
          <Version />
          <span className="who">
            <strong>{me.displayName}</strong>
            <small>
              {me.orgUnit}, {me.terminal}
            </small>
          </span>
          <ThemeChoice />
          <a href="https://github.com/core5gaBssOss/core5gaBssOss/blob/main/docs/console-manual/README.md" target="_blank" rel="noreferrer">
            Manual
          </a>
          <button onClick={() => void logout()}>Sign out</button>
        </header>
        <main id="main">
          {here === 'overview' && may('overview') && <OverviewScreen network={network} />}
          {here === 'databases' && may('databases') && <DatabasesScreen node={second} setting={third} />}
          {area === 'functions' && may('functions') && <FunctionsScreen network={network} only={second} visible={seesFunction} />}
          {area === '' && here === 'functions' && <FunctionsScreen network={network} only="" visible={seesFunction} />}
          {area === 'nf' && seesFunction(second) && (
            <FunctionScreen
              key={second}
              id={second}
              part={third}
              topic={fourth}
              states={states}
              node={network.view?.nodes.find((n) => n.node === second)}
              can={has}
              onNewProduct={(p) => {
                setDraft(p);
                window.location.hash = '#/products/new';
              }}
            />
          )}
          {area === 'nf' && !seesFunction(second) && <p>You may not see {nameOf(second)}.</p>}
          {here === 'points' && may('points') && <PointsScreen />}
          {here === 'products' && seesProducts && (
            <ProductsScreen
              view={(['ready', 'new'].includes(second) ? second : 'list') as ProductsView}
              canPropose={mayPropose}
              draft={draft}
              onDraftTaken={taken}
            />
          )}
          {here === 'purses' && may('purses') && <PursesScreen />}
          {here === 'charging' && may('charging') && <ChargingScreen canSet={has('charging_fact:set')} canExplain={has('charge:read')} />}
          {here === 'catalog' && may('catalog') && (
            <CatalogScreen canPropose={has('product_offering:create') || has('product_offering_price:create')} />
          )}
          {here === 'onboarding' && may('onboarding') && <OnboardingScreen />}
          {here === 'company' && may('company') && <CompanyLimitsScreen />}
          {here === 'consent' && may('consent') && <ConsentScreen />}
          {here === 'subscriber' && may('subscriber') && <SubscriberScreen />}
          {area === 'data' &&
            tables
              .filter((t) => t.function === second && t.name === third)
              .map((t) => <TableScreen key={`${second}/${third}`} table={t} canChange={has('function_table:change')} />)}
          {here === 'approvals' && may('approvals') && <ApprovalsScreen />}
          {allowed.length === 0 && <p>Your account has no permissions here. Contact your security administrator.</p>}
        </main>
      </div>
    </div>
  );
}
