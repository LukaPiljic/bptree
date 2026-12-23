// One-click stories. Pure data (no DOM), so Node imports it: web/test/smoke.mjs replays every
// scenario on the real wasm tree and checks it still shows the event it exists to show.
//
// `setup` runs instantly, `ops` are animated step by step. `expect` is the TraceKind the
// animated part must emit at least once.

import type { Op, OpType, PageSize, Policy, TraceKind } from './types.ts';

export interface Scenario {
  id: string;
  title: string;
  blurb: string;
  pageSize: PageSize;
  policy: Policy;
  setup: Op[];
  ops: Op[];
  expect: TraceKind;
}

const range = (type: OpType, first: number, last: number): Op[] => {
  const ops: Op[] = [];
  const step = first <= last ? 1 : -1;
  for (let k = first; k !== last + step; k += step) ops.push({ type, key: k });
  return ops;
};
const ins = (a: number, b = a) => range('insert', a, b);
const del = (a: number, b = a) => range('erase', a, b);

export const scenarios: Scenario[] = [
  {
    id: 'root-split',
    title: 'Show me a root split',
    blurb: 'Six keys fill the root leaf; the seventh splits it and the tree grows a level.',
    pageSize: 128,
    policy: 'eager',
    setup: ins(1, 6),
    ops: ins(7),
    expect: 'NewRoot',
  },
  {
    id: 'copy-vs-move-up',
    title: 'Copy up vs. move up',
    blurb: 'A leaf split copies its separator up; the inner split it causes moves one up.',
    pageSize: 128,
    policy: 'eager',
    setup: ins(1, 26),
    ops: ins(27),
    expect: 'InnerSplit',
  },
  {
    id: 'borrow',
    title: 'Borrow from a sibling',
    blurb: 'A leaf drops below half full and evens out with its left sibling.',
    pageSize: 128,
    policy: 'eager',
    setup: ins(1, 7),
    ops: del(7),
    expect: 'BorrowFromLeft',
  },
  {
    id: 'merge-and-collapse',
    title: 'Merge and root collapse',
    blurb: 'No sibling can lend, two leaves merge, and the root is left with one child.',
    pageSize: 128,
    policy: 'eager',
    setup: [...ins(1, 7), ...del(7)],
    ops: del(6),
    expect: 'RootCollapse',
  },
  {
    id: 'eager-erase',
    title: 'Erase under Eager',
    blurb: 'The same erases as the next story: Eager rebalances as soon as a leaf is half empty.',
    pageSize: 128,
    policy: 'eager',
    setup: ins(1, 30),
    ops: del(1, 4),
    expect: 'BorrowFromRight',
  },
  {
    id: 'lazy-erase',
    title: 'Erase under Only when empty',
    blurb: 'The same erases under OnlyWhenEmpty: nothing moves until the leaf is empty.',
    pageSize: 128,
    policy: 'lazy',
    setup: ins(1, 30),
    ops: del(1, 4),
    expect: 'MergeLeaves',
  },
];

export function findScenario(id: string): Scenario | null {
  return scenarios.find((s) => s.id === id) ?? null;
}
