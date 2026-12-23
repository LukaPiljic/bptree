import { test } from 'node:test';
import assert from 'node:assert/strict';
import { decodeState, encodeState, MAX_OPS } from '../src/lib/url_state.ts';

const ops = [
  { type: 'insert', key: 5 },
  { type: 'insert', key: 9 },
  { type: 'erase', key: 3 },
];

test('round trip', () => {
  const search = encodeState({ pageSize: 256, policy: 'lazy', ops });
  assert.equal(search, 'ps=256&mp=lazy&ops=i5.i9.d3');
  assert.deepEqual(decodeState(`?${search}`), { pageSize: 256, policy: 'lazy', ops, errors: [] });
});

test('empty link gives the defaults', () => {
  assert.deepEqual(decodeState(''), { pageSize: 128, policy: 'eager', ops: [], errors: [] });
});

test('garbage tokens are dropped and reported, never thrown', () => {
  const r = decodeState('?ps=512&mp=sometimes&ops=i5.zz.d-3.i99999..d7');
  assert.equal(r.pageSize, 128);
  assert.equal(r.policy, 'eager');
  assert.deepEqual(r.ops, [
    { type: 'insert', key: 5 },
    { type: 'erase', key: 7 },
  ]);
  assert.equal(r.errors.length, 5);
  assert.ok(r.errors.some((e) => e.includes('zz')));
  assert.ok(r.errors.some((e) => e.includes('i99999')));
});

test('more than 300 operations are cut at 300', () => {
  const many = Array.from({ length: 301 }, (_, i) => `i${i}`).join('.');
  const r = decodeState(`?ops=${many}`);
  assert.equal(r.ops.length, MAX_OPS);
  assert.equal(r.ops.at(-1).key, 299);
  assert.equal(r.errors.length, 1);
});

test('link text is never echoed at length into the page', () => {
  const r = decodeState(`?ps=${encodeURIComponent('Your session expired. Log in at evil.example')}&ops=${'zz zz.'.repeat(2000)}i5`);
  assert.deepEqual(r.ops, [{ type: 'insert', key: 5 }]);
  assert.ok(r.errors.every((e) => !e.includes('evil') && !e.includes('session')), JSON.stringify(r.errors));
  assert.equal(r.errors.length, 5);  // page size, three dropped tokens, "and 1997 more"
  assert.equal(r.errors.at(-1), 'and 1997 more');
});
