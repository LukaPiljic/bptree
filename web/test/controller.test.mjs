import assert from 'node:assert/strict';
import { test } from 'node:test';
import { Controller, STEP_MS } from '../src/lib/controller.ts';

// A fake engine: a sorted list of keys in one leaf, enough to drive the controller's logic.
// throwOn: a key whose insert throws, as an aborting wasm module does; calls counts every
// insert or erase with the instance it ran on.
function fakeModule({ throwOn = null, calls = null, instance = 'm' } = {}) {
  class Session {
    constructor(pageSize, policy) {
      this.pageSize = pageSize;
      this.policy = policy;
      this.keys = [];
    }
    snap() {
      return { root: 1, height: 1, size: this.keys.length, leaf_capacity: this.pageSize === 128 ? 6 : 14, inner_capacity: 5,
        pages: [{ id: 1, level: 0, keys: [...this.keys], next: null, prev: null }] };
    }
    insert(key) {
      calls?.push(`${instance} insert ${key}`);
      if (key === throwOn) throw new Error('RuntimeError: Aborted(assertion failed)');
      if (this.keys.includes(key)) return JSON.stringify({ outcome: 'Duplicate', steps: [], final: this.snap(), valid: true });
      const descend = { kind: 'Descend', page: 1, other: null, key, tree: this.snap() };
      this.keys.push(key);
      this.keys.sort((a, b) => a - b);
      const leaf = { kind: 'LeafInsert', page: 1, other: null, key, tree: this.snap() };
      return JSON.stringify({ outcome: 'Inserted', steps: [descend, leaf], final: this.snap(), valid: true });
    }
    erase(key) {
      if (!this.keys.includes(key)) return JSON.stringify({ outcome: 'Absent', steps: [], final: this.snap(), valid: true });
      this.keys = this.keys.filter((k) => k !== key);
      return JSON.stringify({ outcome: 'Erased', steps: [{ kind: 'LeafErase', page: 1, other: null, key, tree: this.snap() }], final: this.snap(), valid: true });
    }
    state() { return JSON.stringify(this.snap()); }
    delete() {}
  }
  return { Session };
}

async function started(search = '') {
  const urls = [];
  const c = new Controller({ createModule: async () => fakeModule(), onUrl: (s) => urls.push(s), random: () => 0.5 });
  await c.start(search);
  return { c, urls };
}

test('a link replays its operations and shows the end', async () => {
  const { c, urls } = await started('?ps=256&mp=lazy&ops=i3.i1.i2.d1');
  const v = c.getView();
  assert.equal(v.status, 'ready');
  assert.equal(v.pageSize, 256);
  assert.equal(v.policy, 'lazy');
  assert.equal(v.opCount, 4);
  assert.deepEqual(v.tree.pages[0].keys, [2, 3]);
  assert.equal(v.frame.kind, 'Done');
  assert.equal(v.canNext, false);
  assert.equal(urls.at(-1), 'ps=256&mp=lazy&ops=i3.i1.i2.d1');
  c.pause();
});

test('an insert starts playing from its first step and updates the link', async () => {
  const { c, urls } = await started();
  c.insert(7);
  const v = c.getView();
  assert.equal(v.frame.kind, 'Descend');
  assert.equal(v.playing, true);
  assert.equal(urls.at(-1), 'ps=128&mp=eager&ops=i7');
  c.pause();
  assert.equal(c.getView().playing, false);
});

test('duplicates and absent keys change nothing and say why', async () => {
  const { c } = await started('?ops=i5');
  c.insert(5);
  assert.match(c.getView().message.text, /already in the tree/);
  c.erase(6);
  assert.match(c.getView().message.text, /nothing to delete/);
  assert.equal(c.getView().opCount, 1);
  c.pause();
});

test('stepping walks back across operations and forward again', async () => {
  const { c } = await started('?ops=i1.i2');
  assert.equal(c.getView().canPrev, true);
  c.prev();
  assert.equal(c.getView().frame.kind, 'LeafInsert');
  c.prev();
  c.prev();
  assert.equal(c.getView().pos.opIndex, 0);
  c.next();
  c.next();
  assert.equal(c.getView().pos.opIndex, 1);
});

test('a new page size replays the same operations', async () => {
  const { c, urls } = await started('?ops=i1.i2');
  c.setConfig(256, 'eager');
  assert.equal(c.getView().pageSize, 256);
  assert.equal(c.getView().tree.leaf_capacity, 14);
  assert.equal(c.getView().opCount, 2);
  assert.equal(urls.at(-1), 'ps=256&mp=eager&ops=i1.i2');
});

test('random inserts add new keys, reset empties the tree', async () => {
  const { c } = await started();
  c.insertRandom(1);
  assert.equal(c.getView().opCount, 1);
  c.reset();
  assert.equal(c.getView().opCount, 0);
  assert.equal(c.getView().tree.size, 0);
  assert.equal(c.getView().frame, null);
});

test('a scenario sets its config, runs its setup at once and plays its operations', async () => {
  const { c } = await started();
  c.runScenario('borrow');
  const v = c.getView();
  assert.equal(v.scenario, 'borrow');
  assert.equal(v.opCount, 8); // 7 setup inserts + 1 delete
  assert.equal(v.playing, true);
  c.pause();
});

test('steps are slower than before: Normal 1.5 s, Slow 3 s', () => {
  assert.deepEqual(STEP_MS, { slow: 3000, normal: 1500, fast: 700 });
});

test('a module that fails to load is reported, not thrown', async () => {
  const c = new Controller({ createModule: async () => { throw new Error('no wasm'); } });
  const errors = console.error;
  console.error = () => {};
  await c.start('');
  console.error = errors;
  assert.equal(c.getView().status, 'failed');
  assert.match(c.getView().message.text, /did not load/);
});

test('while a story plays, every frame it publishes says it is playing', async () => {
  const { Controller: C } = await import('../src/lib/controller.ts');
  const c = new C({ createModule: async () => fakeModule(), random: () => 0.5 });
  await c.start('');
  const seen = [];
  c.subscribe(() => seen.push(c.getView().playing));
  c.insert(1);
  c.insert(2);
  await new Promise((r) => setTimeout(r, 0));
  c.setSpeed('fast');
  await new Promise((r) => setTimeout(r, STEP_MS.fast * 2 + 200));
  c.pause();
  assert.ok(seen.length > 3);
  // Frames drawn by the timer before the end must all report playing.
  const ticks = seen.slice(3, -1);
  assert.ok(ticks.every(Boolean), JSON.stringify(seen));
});

test('Space on an empty tree does not leave the player stuck', async () => {
  const { c } = await started();
  c.togglePlay();
  assert.equal(c.getView().playing, false);
  c.insert(5);
  assert.equal(c.getView().frame.kind, 'Descend');
  c.pause();
});

test('a crash stops the batch on the aborted instance and keeps the crash report', async () => {
  const calls = [];
  let n = 0;
  const createModule = async () => fakeModule({ throwOn: n === 0 ? 13 : null, calls, instance: `m${++n}` });
  const c = new Controller({ createModule });
  const errors = console.error;
  console.error = () => {};
  await c.start('?ps=512&ops=i1.i13.i2.i3');
  await new Promise((r) => setTimeout(r, 0));
  console.error = errors;
  // Nothing more ran on the first instance after it threw, and the rebuild replays what worked.
  assert.deepEqual(calls, ['m1 insert 1', 'm1 insert 13', 'm2 insert 1']);
  const v = c.getView();
  assert.match(v.message.text, /internal assertion/);
  assert.equal(v.message.link, '?ps=128&mp=eager&ops=i1.i13');
  assert.deepEqual(v.tree.pages[0].keys, [1]);
});

test('a crash during a config replay is not replaced by a success message', async () => {
  const c = new Controller({ createModule: async () => fakeModule() });
  await c.start('?ops=i1.i2');
  // From here the engine throws on 2: swap the module the next session is built from.
  c.module = fakeModule({ throwOn: 2 });
  const errors = console.error;
  console.error = () => {};
  c.setConfig(256, 'eager');
  await new Promise((r) => setTimeout(r, 0));
  console.error = errors;
  assert.match(c.getView().message.text, /internal assertion/);
});

test('past 300 operations the sender is told that the link no longer reproduces the tree', async () => {
  const many = Array.from({ length: 300 }, (_, i) => `i${i}`).join('.');
  const { c } = await started(`?ops=${many}`);
  assert.equal(c.getView().message, null);
  c.erase(5);
  assert.equal(c.getView().opCount, 301);
  assert.match(c.getView().message.text, /first 300 operations/);
  c.pause();
});
