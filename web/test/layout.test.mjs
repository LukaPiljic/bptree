import assert from 'node:assert/strict';
import { test } from 'node:test';
import { fitScale, geometry, layout, PAGE_H } from '../src/lib/layout.ts';

// Insert 1..7 on 128-byte pages: root p3 [5] over leaves p1 [1..4] and p2 [5..7].
const split = {
  root: 3, height: 2, size: 7, leaf_capacity: 6, inner_capacity: 5,
  pages: [
    { id: 3, level: 1, keys: [5], children: [1, 2] },
    { id: 1, level: 0, keys: [1, 2, 3, 4], next: 2, prev: null },
    { id: 2, level: 0, keys: [5, 6, 7], next: null, prev: 1 },
  ],
};

test('pages are drawn to scale: header is 32 of 128 bytes, slots fill the rest', () => {
  const g = geometry(split);
  assert.equal(g.bytes, 128);
  assert.ok(Math.abs(g.header / g.width - 0.25) < 1e-9);
  assert.ok(Math.abs(g.header + 6 * g.leafSlot - g.width) < 1e-9);
  assert.equal(g.tailBytes, 128 - 32 - 5 * 8 - 6 * 8);
});

test('leaves in tree order, the root centred over them, one row per level', () => {
  const l = layout(split);
  const [p1, p2, p3] = [l.pages.get(1), l.pages.get(2), l.pages.get(3)];
  assert.ok(p1.x < p2.x);
  assert.equal(p1.y, p2.y);
  assert.ok(p3.y < p1.y);
  assert.ok(Math.abs(p3.x - (p1.x + p2.x) / 2) < 1e-9);
  assert.ok(l.height >= p1.y + PAGE_H);
});

test('keys have stable ids: leaf keys L<k>, separators I<k>', () => {
  const ids = layout(split).keys.map((k) => k.id).sort();
  assert.deepEqual(ids, ['I5', 'L1', 'L2', 'L3', 'L4', 'L5', 'L6', 'L7']);
});

test('a key keeps its id when it moves to another page', () => {
  const before = layout(split).keys.find((k) => k.id === 'L4');
  const moved = structuredClone(split);
  moved.pages[1].keys = [1, 2, 3];
  moved.pages[2].keys = [4, 5, 6, 7];
  const after = layout(moved).keys.find((k) => k.id === 'L4');
  assert.equal(before.pageId, 1);
  assert.equal(after.pageId, 2);
  assert.ok(after.x > before.x);
});

test('a split half no parent points at yet is placed next to its left neighbour and marked', () => {
  const orphan = structuredClone(split);
  orphan.pages[0].children = [1];
  const l = layout(orphan);
  assert.equal(l.pages.get(2).orphan, true);
  assert.ok(l.pages.get(2).x > l.pages.get(1).x);
});

test('edges leave from the pointer cells, the leaf chain links neighbours', () => {
  const l = layout(split);
  assert.deepEqual(l.edges.map((e) => e.id), ['3-1', '3-2']);
  assert.deepEqual(l.chain.map((e) => e.id), ['1>2']);
});

test('fitScale grows to fill the box, within its limits', () => {
  assert.equal(fitScale(100, 50, 1000, 1000), 1.3);
  assert.equal(fitScale(1000, 100, 500, 1000), 0.5);
  assert.equal(fitScale(10000, 100, 500, 1000), 0.45);
});
