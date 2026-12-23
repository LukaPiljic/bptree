// The tree as a link: ?ps=128&mp=eager&ops=i5.i9.d3 replays inserts (i) and deletes (d) on a
// fresh tree with that page size and merge policy. The tree's shape depends on the order of
// operations, not only on the keys, so the link stores the operations themselves.
//
// decodeState never throws: bad tokens are dropped and reported in `errors`, and more than
// MAX_OPS operations are cut.

import type { Op, PageSize, Policy } from './types.ts';

export const MAX_OPS = 300;
export const PAGE_SIZES: readonly PageSize[] = [128, 256];
export const POLICIES: readonly Policy[] = ['eager', 'lazy'];

export interface UrlState {
  pageSize: PageSize;
  policy: Policy;
  ops: Op[];
}

export function encodeOp({ type, key }: Op): string {
  return `${type === 'erase' ? 'd' : 'i'}${key}`;
}

export function encodeState({ pageSize, policy, ops }: UrlState): string {
  const params = new URLSearchParams();
  params.set('ps', String(pageSize));
  params.set('mp', policy);
  if (ops.length > 0) params.set('ops', ops.map(encodeOp).join('.'));
  return params.toString().replace(/%2E/gi, '.');
}

export function decodeState(search: string | null | undefined): UrlState & { errors: string[] } {
  const errors: string[] = [];
  const params = new URLSearchParams(search ?? '');

  let pageSize: PageSize = 128;
  if (params.has('ps')) {
    const ps = Number(params.get('ps'));
    if (ps === 128 || ps === 256) pageSize = ps;
    else errors.push('the page size is not 128 or 256');
  }

  let policy: Policy = 'eager';
  if (params.has('mp')) {
    const mp = params.get('mp');
    if (mp === 'eager' || mp === 'lazy') policy = mp;
    else errors.push('the merge policy is not eager or lazy');
  }

  // Link text is shown in the page, so a dropped token is quoted only when it looks like an
  // operation (a letter and digits), at most three of them, and the rest are counted.
  const ops: Op[] = [];
  const dropped: string[] = [];
  const raw = params.get('ops');
  if (raw) {
    for (const token of raw.split('.')) {
      if (token === '') continue;
      const m = /^([id])(\d{1,4})$/.exec(token);
      if (!m) {
        dropped.push(token);
        continue;
      }
      ops.push({ type: m[1] === 'd' ? 'erase' : 'insert', key: Number(m[2]) });
    }
  }
  for (const token of dropped.slice(0, 3)) {
    errors.push(/^[a-z0-9-]{1,8}$/i.test(token) ? `dropped "${token}"` : 'dropped an operation that is not i<key> or d<key>');
  }
  if (dropped.length > 3) errors.push(`and ${dropped.length - 3} more`);
  if (ops.length > MAX_OPS) {
    errors.push(`cut ${ops.length - MAX_OPS} operations after the first ${MAX_OPS}`);
    ops.length = MAX_OPS;
  }
  return { pageSize, policy, ops, errors };
}
