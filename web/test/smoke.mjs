// Smoke test of the WebAssembly module under plain Node (no packages): the real tree, through
// the embind Session, builds and drains a tree, and every scenario of the page still shows the
// event it exists to show. Run by ctest in the wasm preset:
//   node web/test/smoke.mjs build/wasm/tools/viz/bptree_viz.mjs

import assert from 'node:assert/strict';
import path from 'node:path';
import { pathToFileURL } from 'node:url';
import { scenarios } from '../src/lib/scenarios.ts';

const modulePath = process.argv[2];
assert.ok(modulePath, 'usage: node smoke.mjs <path to bptree_viz.mjs>');
const { default: createBptreeViz } = await import(pathToFileURL(path.resolve(modulePath)).href);
const viz = await createBptreeViz();

function run(session, op) {
  const result = JSON.parse(op.type === 'erase' ? session.erase(op.key) : session.insert(op.key));
  assert.equal(result.valid, true, `tree invalid after ${op.type} ${op.key}`);
  return result;
}

// Insert 1 to 30, then erase them all, on both page sizes and policies.
for (const pageSize of [128, 256]) {
  for (const policy of ['eager', 'lazy']) {
    const session = new viz.Session(pageSize, policy);
    const kinds = new Set();
    for (let k = 1; k <= 30; ++k) {
      const r = run(session, { type: 'insert', key: k });
      assert.equal(r.outcome, 'Inserted');
      for (const s of r.steps) kinds.add(s.kind);
    }
    assert.ok(kinds.has('NewRoot'), `${pageSize}/${policy}: no NewRoot step`);
    assert.equal(JSON.parse(session.state()).size, 30);
    let last;
    for (let k = 1; k <= 30; ++k) {
      last = run(session, { type: 'erase', key: k });
      assert.equal(last.outcome, 'Erased');
    }
    assert.equal(last.final.size, 0);
    assert.equal(last.final.height, 1);
    session.delete();
  }
}

// Bad numbers from JavaScript are rejected before they are cast.
{
  const session = new viz.Session(128, 'eager');
  for (const bad of [-1, 2.5, 10000, Number.NaN, Infinity, 1e20]) {
    assert.equal(JSON.parse(session.insert(bad)).outcome, 'Rejected', `insert(${bad})`);
  }
  assert.equal(JSON.parse(session.insert(5)).outcome, 'Inserted');
  assert.equal(JSON.parse(session.insert(5)).outcome, 'Duplicate');
  assert.equal(JSON.parse(session.erase(6)).outcome, 'Absent');
  session.reset(256, 'lazy');
  const state = JSON.parse(session.state());
  assert.equal(state.leaf_capacity, 14);
  assert.equal(state.size, 0);
  session.delete();
}

// Every scenario, replayed on the wasm session, emits its expected kind in the animated part.
for (const s of scenarios) {
  const session = new viz.Session(s.pageSize, s.policy);
  for (const op of s.setup) run(session, op);
  const kinds = new Set();
  for (const op of s.ops) {
    const r = run(session, op);
    assert.ok(r.steps.length > 0, `${s.id}: ${op.type} ${op.key} did nothing`);
    for (const step of r.steps) kinds.add(step.kind);
  }
  assert.ok(kinds.has(s.expect), `${s.id}: expected ${s.expect}, saw ${[...kinds].join(', ')}`);
  session.delete();
}

console.log(`viz smoke: ok (${scenarios.length} scenarios)`);
