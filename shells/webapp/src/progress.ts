/** Seconds until a step ends, at the speed it had so far; null while too little is done to tell. */
export function secondsLeft(ms: number, done: number, total: number): number | null {
  if (ms < 1000 || done >= total || done < total * 0.05) return null;
  return ms / 1000 * (total - done) / done;
}

export function formatSeconds(seconds: number): string {
  const s = Math.ceil(seconds);
  return s < 60 ? `${s} s` : `${Math.floor(s / 60)} min ${s % 60} s`;
}
