import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Player } from '../src/lib/player.ts';

// An operation with n steps (the player adds the final Done frame).
function op(key, n) {
  const tree = { pages: [], size: 0, height: 1, root: 1 };
  const steps = Array.from({ length: n }, (_, i) => ({ kind: `S${i}`, page: 1, other: null, key, tree }));
  return [{ type: 'insert', key }, { outcome: 'Inserted', steps, final: tree, valid: true }];
}

// A timer the test runs by hand.
function fakeTimer() {
  const queue = [];
  return {
    setTimer: (fn) => {
      queue.push(fn);
      return queue.length;
    },
    clearTimer: () => {
      queue.length = 0;
    },
    runAll() {
      let guard = 0;
      while (queue.length > 0 && guard++ < 1000) queue.shift()();
    },
    queue,
  };
}

test('plays three queued operations in order', () => {
  const shown = [];
  const timer = fakeTimer();
  const player = new Player((frame, pos) => shown.push(`${pos.opIndex}:${frame.kind}`), timer);
  player.load(...op(1, 1));
  player.play(10);
  player.load(...op(2, 2)); // arrive while the first story plays: queued
  player.load(...op(3, 1));
  assert.equal(player.busy, true);
  timer.runAll();
  assert.deepEqual(shown, ['0:S0', '0:Done', '1:S0', '1:S1', '1:Done', '2:S0', '2:Done']);
  assert.equal(player.busy, false);
  assert.equal(player.atEnd(), true);
});

test('prev at step 0 goes to the last step of the operation before', () => {
  const shown = [];
  const player = new Player((frame, pos) => shown.push(`${pos.opIndex}:${pos.stepIndex}:${frame.kind}`), fakeTimer());
  player.load(...op(1, 2));
  player.jumpToEnd();
  player.load(...op(2, 1));
  assert.equal(player.opIndex, 1);
  assert.equal(player.stepIndex, 0);
  assert.equal(player.prev(), true);
  assert.equal(shown.at(-1), '0:2:Done');
});

test('prev at the very start does nothing', () => {
  const shown = [];
  const player = new Player((frame) => shown.push(frame.kind), fakeTimer());
  assert.equal(player.prev(), false); // empty player
  player.load(...op(1, 2));
  const before = shown.length;
  assert.equal(player.prev(), false);
  assert.equal(shown.length, before);
  assert.equal(player.opIndex, 0);
  assert.equal(player.stepIndex, 0);
});

test('an operation loaded while paused in the past waits for next()', () => {
  const shown = [];
  const player = new Player((frame, pos) => shown.push(`${pos.opIndex}:${frame.kind}`), fakeTimer());
  player.load(...op(1, 1));
  player.load(...op(2, 1)); // the player was not at the end: stays on op 0
  assert.equal(player.opIndex, 0);
  player.next();
  player.next();
  assert.equal(shown.at(-1), '1:S0');
});

test('play() on an empty player starts no timer and the next operation plays', () => {
  const shown = [];
  const timer = fakeTimer();
  const p = new Player((frame) => shown.push(frame.kind), timer);
  p.play(10);
  assert.equal(timer.queue.length, 0);
  assert.equal(p.playing, false);
  p.load(...op(1, 2));
  assert.deepEqual(shown, ['S0']);
});
