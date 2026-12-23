// The shapes the C++ engine returns (tools/viz/session.hpp, to_json). Everything here is read,
// never computed: the browser only draws what the tree reports.

export type PageSize = 128 | 256;
export type Policy = 'eager' | 'lazy';
export type OpType = 'insert' | 'erase';

export interface Op {
  type: OpType;
  key: number;
}

export interface PageView {
  id: number;
  level: number; // 0 = leaf
  keys: number[];
  children?: number[]; // inner pages
  next?: number | null; // leaves: the leaf chain
  prev?: number | null;
}

export interface Snapshot {
  root: number;
  height: number;
  size: number;
  leaf_capacity: number;
  inner_capacity: number;
  pages: PageView[];
}

export type TraceKind =
  | 'Descend' | 'LeafInsert' | 'LeafUpdate' | 'LeafErase' | 'LeafSplit' | 'InnerSplit' | 'NewRoot'
  | 'BorrowFromLeft' | 'BorrowFromRight' | 'MergeLeaves' | 'MergeInner' | 'RootCollapse' | 'PageFree';

export interface Step {
  kind: TraceKind;
  page: number;
  other: number | null;
  key: number | null;
  tree: Snapshot;
}

export type Outcome = 'Inserted' | 'Updated' | 'Erased' | 'Duplicate' | 'Absent' | 'Rejected';

export interface OpResult {
  outcome: Outcome;
  steps: Step[];
  final: Snapshot;
  valid: boolean;
}

// A frame on screen: one step of an operation, or the final "Done" frame after it.
export interface Frame {
  kind: TraceKind | 'Done';
  page: number | null;
  other: number | null;
  key: number | null;
  tree: Snapshot;
  done: boolean;
}

export interface Entry {
  op: Op;
  result: OpResult;
}
