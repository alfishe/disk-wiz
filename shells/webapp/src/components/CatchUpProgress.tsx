import { useEffect, useState } from 'react';
import { formatNum } from '../theme';
import { formatSeconds, secondsLeft } from '../progress';

/** `since`: when the first word of this step came, by performance.now(). */
export interface Progress { current: number; total: number; message: string; since: number }

/** What a catch-up is doing, how much of it is done, and about how long it still takes. */
export function CatchUpProgress({ progress }: { progress: Progress | null }) {
  const step = progress?.message ?? 'Starting…';
  const [now, setNow] = useState(() => performance.now());
  const [began] = useState(now);
  useEffect(() => {
    const timer = setInterval(() => setNow(performance.now()), 500);
    return () => clearInterval(timer);
  }, []);

  const { current = 0, total = 0 } = progress ?? {};
  const known = total > 0;
  const part = known ? Math.min(current / total, 1) : 0;
  const left = progress ? secondsLeft(now - progress.since, current, total) : null;
  const details = [
    known && `${formatNum(current)} of about ${formatNum(total)}`,
    known && `${Math.floor(part * 100)}%`,
    left !== null && `about ${formatSeconds(left)} left in this step`,
    `${formatSeconds(Math.max(now - began, 0) / 1000)} so far`,
  ].filter(Boolean).join(' · ');

  return (
    <div style={{ flex: 1, minWidth: 0, color: 'var(--warn-tx)', fontSize: 13 }}>
      <div style={{ display: 'flex', justifyContent: 'space-between', gap: 16, flexWrap: 'wrap' }}>
        <strong>{step}</strong>
        <span style={{ fontVariantNumeric: 'tabular-nums' }}>{details}</span>
      </div>
      <div role="progressbar" aria-label={step} aria-valuemin={0} aria-valuemax={100} aria-valuenow={known ? Math.floor(part * 100) : undefined}
        style={{ height: 6, marginTop: 8, borderRadius: 3, overflow: 'hidden', background: 'var(--track)' }}>
        <div style={{ height: '100%', width: known ? `${part * 100}%` : '100%', opacity: known ? 1 : 0.35, background: 'var(--warn)', transition: 'width 0.2s' }} />
      </div>
    </div>
  );
}
