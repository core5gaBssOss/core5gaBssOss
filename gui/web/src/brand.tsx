// The product's own look (ADR-1066): its mark, its name, its icons and its colour themes.
import { useEffect, useState } from 'react';

import { call } from './api';
import logo from './assets/logo.svg';

// ADR-1075: the installation records its version in the database; nothing here knows it.
interface Installed {
  version: string;
  state: string;
  installedAt: string;
}
export function Version() {
  const [is, setIs] = useState<Installed | null | 'unknown'>(null);
  useEffect(() => {
    void call('GET', '/api/version').then((r) => setIs(r.ok ? (r.body as Installed) : 'unknown'));
  }, []);
  if (is === null) return null;
  if (is === 'unknown') return <span className="version">Version unknown</span>;
  return (
    <span className="version" title={`Installed ${new Date(is.installedAt).toLocaleString()}`}>
      Version {is.version}
      {is.state !== 'released' && ` (${is.state})`}
    </span>
  );
}

export function Brand({ large }: { large?: boolean }) {
  return (
    <span className={large ? 'brand large' : 'brand'}>
      <img src={logo} alt="" />
      <span>
        <strong>
          core5ga<em>BssOss</em>
        </strong>
        <small>5G-Advanced core, BSS and OSS</small>
      </span>
    </span>
  );
}

const PATHS: Record<string, string> = {
  overview: 'M4 13h6V4H4zM14 20h6v-9h-6zM4 20h6v-4H4zM14 8h6V4h-6z',
  functions: 'M12 3l8 4.5v9L12 21l-8-4.5v-9zM12 12l8-4.5M12 12v9M12 12L4 7.5',
  products: 'M3 11V4h7l11 11-7 7zM7.5 8.5h.01',
  customers: 'M9 11a4 4 0 100-8 4 4 0 000 8zM2 21c0-4 3-6 7-6s7 2 7 6M16 3.5a4 4 0 010 7.5M18 15.5c2.5.7 4 2.5 4 5.5',
  approvals: 'M12 3l8 3v6c0 5-3.5 8-8 9-4.5-1-8-4-8-9V6zM8.5 12l2.5 2.5 4.5-5',
  points: 'M5 8a3 3 0 100-6 3 3 0 000 6zM19 22a3 3 0 100-6 3 3 0 000 6zM7 7l10 10M19 8a3 3 0 100-6 3 3 0 000 6zM5 22a3 3 0 100-6 3 3 0 000 6zM17 7L7 17',
  menu: 'M4 6h16M4 12h16M4 18h16',
};
export function Icon({ name }: { name: string }) {
  return (
    <svg className="icon" viewBox="0 0 24 24" aria-hidden="true" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round">
      <path d={PATHS[name] ?? ''} />
    </svg>
  );
}

// The logo's own colours are the brand, on every screen. The other choice is for people who need more contrast.
const THEMES = [
  ['brand', 'Brand colours'],
  ['contrast', 'High contrast'],
] as const;
const KEY = 'theme';
const kept = () => {
  try {
    return localStorage.getItem(KEY) === 'contrast' ? 'contrast' : 'brand';
  } catch {
    return 'brand'; // the browser keeps nothing
  }
};
const apply = (theme: string) => {
  document.documentElement.dataset.theme = theme;
};

export function ThemeChoice() {
  const [theme, setTheme] = useState<string>(kept);
  useEffect(() => apply(theme), [theme]);
  return (
    <select
      aria-label="Colour theme"
      value={theme}
      onChange={(e) => {
        setTheme(e.target.value);
        try {
          localStorage.setItem(KEY, e.target.value);
        } catch {
          /* it lasts until the page is closed */
        }
      }}
    >
      {THEMES.map(([id, label]) => (
        <option key={id} value={id}>
          {label}
        </option>
      ))}
    </select>
  );
}
export const startTheme = () => apply(kept());
