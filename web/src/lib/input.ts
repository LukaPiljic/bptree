// Key input: the page checks a key before anything reaches C++ (which checks it again).
// Keys are whole numbers from 0 to 9999; surrounding spaces are fine, nothing else is.

export const MAX_KEY = 9999;

export type ParsedKey = { ok: true; key: number } | { ok: false; reason: string };

export function parseKey(text: unknown): ParsedKey {
  const t = String(text ?? '').trim();
  if (t === '') return { ok: false, reason: 'Type a key first.' };
  if (t.startsWith('-')) return { ok: false, reason: 'Keys are not negative: use 0 to 9999.' };
  if (!/^\d+$/.test(t)) return { ok: false, reason: 'Keys are whole numbers from 0 to 9999.' };
  const key = Number(t);
  if (key > MAX_KEY) return { ok: false, reason: 'Keys go up to 9999.' };
  return { ok: true, key };
}
