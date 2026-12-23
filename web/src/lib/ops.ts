// Every trace event belongs to one operation family; a family is one colour (styles/tokens.css).

import type { Frame } from './types.ts';

export type OpFamily = 'descend' | 'insert' | 'erase' | 'split' | 'borrow' | 'merge' | 'root' | 'done';

const families: Record<Frame['kind'], OpFamily> = {
  Descend: 'descend',
  LeafInsert: 'insert',
  LeafUpdate: 'insert',
  LeafErase: 'erase',
  LeafSplit: 'split',
  InnerSplit: 'split',
  NewRoot: 'root',
  BorrowFromLeft: 'borrow',
  BorrowFromRight: 'borrow',
  MergeLeaves: 'merge',
  MergeInner: 'merge',
  PageFree: 'merge',
  RootCollapse: 'root',
  Done: 'done',
};

export function opFamily(kind: string): OpFamily {
  return (families as Record<string, OpFamily>)[kind] ?? 'done';
}

export const OP_LEGEND: ReadonlyArray<{ id: OpFamily; name: string }> = [
  { id: 'insert', name: 'insert' },
  { id: 'erase', name: 'erase' },
  { id: 'split', name: 'split' },
  { id: 'borrow', name: 'borrow' },
  { id: 'merge', name: 'merge' },
  { id: 'root', name: 'root change' },
];
