import { test } from 'node:test';
import assert from 'node:assert/strict';
import { parseKey } from '../src/lib/input.ts';

test('accepts whole numbers from 0 to 9999, trimmed', () => {
  assert.deepEqual(parseKey('0'), { ok: true, key: 0 });
  assert.deepEqual(parseKey(' 42 '), { ok: true, key: 42 });
  assert.deepEqual(parseKey('9999'), { ok: true, key: 9999 });
  assert.deepEqual(parseKey('007'), { ok: true, key: 7 });
});

test('rejects everything else before it reaches C++', () => {
  for (const bad of ['', '   ', '-1', '2.5', '1e3', '10000', 'abc', '0x10', '+5', null, undefined]) {
    const r = parseKey(bad);
    assert.equal(r.ok, false, `parseKey(${JSON.stringify(bad)})`);
    assert.equal(typeof r.reason, 'string');
  }
});
