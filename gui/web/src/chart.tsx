// One measure over time. The figures are what the page has seen since it was opened.
import { useEffect, useRef, useState } from 'react';

export interface Point {
  at: number;
  value: number;
}

export const short = (n: number) => (n >= 1e6 ? n.toLocaleString('en', { notation: 'compact', maximumFractionDigits: 1 }) : n >= 100 || n === 0 ? Math.round(n).toLocaleString('en') : n.toFixed(1));

/** A round number not below n. */
const top = (n: number) => {
  const p = 10 ** Math.floor(Math.log10(Math.max(n, 1)));
  return [1, 2, 5, 10].map((f) => f * p).find((x) => x >= n) ?? n;
};

interface Chart {
  points: Point[];
  label: string;
  unit?: string; // behind the value, in the small window
  format?: (n: number) => string;
  detail?: (i: number) => string;
  height?: number;
  most?: number; // the end of the scale, when there is a natural one
  seconds?: boolean;
  waiting?: string;
}

export function LineChart({ points, label, unit = '', format = short, detail, height = 200, most, seconds = true, waiting }: Chart) {
  const box = useRef<HTMLDivElement>(null);
  const [width, setWidth] = useState(640);
  const [at, setAt] = useState<number | null>(null);
  useEffect(() => {
    if (!box.current) return;
    const watch = new ResizeObserver(([e]) => setWidth(Math.max(200, e.contentRect.width)));
    watch.observe(box.current);
    return () => watch.disconnect();
  }, []);
  const L = 58;
  const B = 22;
  const max = most ?? top(Math.max(...points.map((p) => p.value), 1));
  const t0 = points[0]?.at ?? 0;
  const span = Math.max(1, (points.at(-1)?.at ?? 1) - t0);
  const x = (p: Point) => L + ((p.at - t0) / span) * (width - L - 12);
  const y = (v: number) => 10 + (1 - v / max) * (height - B - 10);
  const time = (ms: number) =>
    new Date(ms).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', ...(seconds ? { second: '2-digit' } : {}) });
  if (points.length < 2) {
    return (
      <div ref={box} className="chart empty">
        {waiting ?? 'Measured from the moment you open this page. The first figures are here after a few seconds.'}
      </div>
    );
  }
  const line = points.map((p, i) => `${i ? 'L' : 'M'}${x(p).toFixed(1)} ${y(p.value).toFixed(1)}`).join('');
  const shown = at === null ? null : points[Math.min(at, points.length - 1)];
  const move = (clientX: number) => {
    const px = clientX - box.current!.getBoundingClientRect().left;
    setAt(points.reduce((best, p, i) => (Math.abs(x(p) - px) < Math.abs(x(points[best]) - px) ? i : best), 0));
  };
  return (
    <div ref={box} className="chart" onPointerMove={(e) => move(e.clientX)} onPointerLeave={() => setAt(null)}>
      <svg width={width} height={height} role="img" aria-label={`${label}, now ${format(points.at(-1)!.value)}${unit}`}>
        {[0, 0.5, 1].map((f) => (
          <g key={f}>
            <line className="grid" x1={L} x2={width - 12} y1={y(max * f)} y2={y(max * f)} />
            <text x={L - 8} y={y(max * f) + 4} textAnchor="end">
              {format(max * f)}
            </text>
          </g>
        ))}
        <text x={L} y={height - 4}>
          {time(t0)}
        </text>
        <text x={width - 12} y={height - 4} textAnchor="end">
          {time(points.at(-1)!.at)}
        </text>
        <path className="area" d={`${line}L${x(points.at(-1)!)} ${y(0)}L${x(points[0])} ${y(0)}Z`} />
        <path className="line" d={line} />
        {shown && (
          <>
            <line className="cross" x1={x(shown)} x2={x(shown)} y1={10} y2={height - B} />
            <circle className="dot" cx={x(shown)} cy={y(Math.min(shown.value, max))} r={5} />
          </>
        )}
      </svg>
      {shown && (
        <div className="tooltip" style={{ left: Math.max(0, Math.min(x(shown) + 10, width - 160)), top: 8 }}>
          <strong>
            {format(shown.value)}
            {unit}
          </strong>
          <span>{time(shown.at)}</span>
          {detail && <span>{detail(points.indexOf(shown))}</span>}
        </div>
      )}
    </div>
  );
}
