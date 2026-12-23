import { test } from 'node:test';
import assert from 'node:assert/strict';
import { explain } from '../src/lib/explain.ts';

const tree = {
  root: 3, height: 2, size: 7, leaf_capacity: 6, inner_capacity: 5,
  pages: [
    { id: 3, level: 1, keys: [5], children: [1, 2] },
    { id: 1, level: 0, keys: [1, 2, 3, 4], next: 2, prev: null },
    { id: 2, level: 0, keys: [5, 6, 7], next: null, prev: 1 },
  ],
};

test('leaf split says copied up, with the real numbers', () => {
  const s = explain({ kind: 'LeafSplit', page: 1, other: 2, key: 5, tree }, { previousTree: { ...tree, root: 1 } });
  assert.match(s, /Leaf 1 overflowed \(7 keys, capacity 6\) and split into 1 and 2/);
  assert.match(s, /key 5 is copied up/);
});

test('inner split says moved up, in neither half', () => {
  const s = explain({ kind: 'InnerSplit', page: 3, other: 8, key: 13, tree });
  assert.match(s, /moved up, it stays in neither half/);
});

test('every kind has a sentence', () => {
  const kinds = ['Descend', 'LeafInsert', 'LeafUpdate', 'LeafErase', 'LeafSplit', 'InnerSplit', 'NewRoot',
    'BorrowFromLeft', 'BorrowFromRight', 'MergeLeaves', 'MergeInner', 'RootCollapse', 'PageFree', 'Done'];
  for (const kind of kinds) {
    const s = explain({ kind, page: 1, other: 2, key: 4, tree }, { op: { type: 'insert', key: 4 } });
    assert.ok(s.length > 10 && !s.includes('undefined'), `${kind}: ${s}`);
  }
});
