// One sentence per step, with the real numbers of this tree. The browser decides nothing
// about the tree; it only reads the step (from the C++ trace) and the snapshots around it.
//
// explain(frame, ctx): frame is a step ({kind, page, other, key, tree}) or the final "Done"
// frame; ctx = { op: {type, key}, previousTree, policy, frames, stepIndex }.

import type { Frame, Op, PageView, Policy, Snapshot } from './types.ts';

export interface ExplainContext {
  op?: Op;
  previousTree?: Snapshot | null;
  policy?: Policy;
  frames?: Frame[];
  stepIndex?: number;
}

function pageOf(tree: Snapshot | null | undefined, id: number | null | undefined): PageView | null {
  if (!tree || id === null || id === undefined) return null;
  return tree.pages.find((p) => p.id === id) ?? null;
}

const isLeaf = (p: PageView | null): boolean => p !== null && p.level === 0;
const keysOf = (p: PageView | null) => (p ? p.keys.length : 0);
const nodeWord = (p: PageView | null) => (isLeaf(p) ? 'leaf' : 'inner page');
const list = (keys: number[]) => (keys.length === 0 ? 'no keys' : keys.join(', '));

function minFill(tree: Snapshot, page: PageView | null, policy: Policy | undefined): number {
  if (!page) return 0;
  if (policy === 'lazy') return isLeaf(page) ? 1 : 0;
  return Math.floor((isLeaf(page) ? tree.leaf_capacity : tree.inner_capacity) / 2);
}

export function explain(frame: Frame, ctx: ExplainContext = {}): string {
  const tree = frame.tree;
  const before = ctx.previousTree ?? null;
  const op: Op = ctx.op ?? { type: 'insert', key: frame.key ?? 0 };
  const page = pageOf(tree, frame.page);
  const other = pageOf(tree, frame.other);
  const k = frame.key;

  switch (frame.kind) {
    case 'Descend': {
      if (isLeaf(page)) {
        return `Reached leaf ${frame.page}: key ${k} belongs here (it holds ${list(page?.keys ?? [])}).`;
      }
      const next = ctx.frames?.[(ctx.stepIndex ?? 0) + 1];
      const into = next && next.kind === 'Descend' ? ` and follows the pointer to page ${next.page}` : '';
      return `Inner page ${frame.page} compares ${k} with its separators (${list(page?.keys ?? [])})${into}.`;
    }
    case 'LeafInsert':
      return `Leaf ${frame.page} had room: key ${k} goes in at its sorted place (now ${keysOf(page)} of ${tree.leaf_capacity} keys).`;
    case 'LeafUpdate':
      return `Key ${k} was already in leaf ${frame.page}: only its value is overwritten.`;
    case 'LeafErase': {
      const n = keysOf(page);
      const isRoot = frame.page === tree.root;
      const min = minFill(tree, page, ctx.policy);
      let tail = '';
      if (isRoot) tail = ' The root leaf may hold any number of keys.';
      else if (n < min) tail = ` That is below the minimum of ${min}, so the leaf must be fixed.`;
      else if (ctx.policy === 'lazy' && n > 0) tail = ' Under "Only when empty" that is fine.';
      return `Key ${k} is removed from leaf ${frame.page}, which now holds ${n} of ${tree.leaf_capacity}.${tail}`;
    }
    case 'LeafSplit': {
      const where = frame.page === tree.root || before?.root === frame.page ? 'the new root' : 'the parent';
      return (
        `Leaf ${frame.page} overflowed (${tree.leaf_capacity + 1} keys, capacity ${tree.leaf_capacity}) ` +
        `and split into ${frame.page} and ${frame.other} (${keysOf(page)} | ${keysOf(other)}); ` +
        `key ${k} is copied up into ${where}. It stays in leaf ${frame.other} too: leaves hold all the data.`
      );
    }
    case 'InnerSplit':
      return (
        `Inner page ${frame.page} overflowed (${tree.inner_capacity + 1} keys, capacity ${tree.inner_capacity}) ` +
        `and split into ${frame.page} and ${frame.other}; key ${k} is moved up, it stays in neither half.`
      );
    case 'NewRoot':
      return `The old root split, so the tree grows a new root, page ${frame.page}, holding only key ${k}. Height is now ${tree.height}.`;
    case 'BorrowFromLeft':
    case 'BorrowFromRight': {
      const side = frame.kind === 'BorrowFromLeft' ? 'left' : 'right';
      const word = nodeWord(page);
      const how = isLeaf(page)
        ? 'The two leaves even out their keys'
        : 'Keys rotate through the parent, and children move across with them';
      return (
        `${cap(word)} ${frame.page} fell below its minimum and its ${side} sibling ${frame.other} can spare keys. ` +
        `${how}: now ${keysOf(page)} and ${keysOf(other)}, and the separator in the parent becomes ${k}.`
      );
    }
    case 'MergeLeaves':
      if (k === null || k === undefined) {
        return `Leaf ${frame.other} is empty, so it leaves the tree; its parent ${frame.page} then drops the pointer to it. "Only when empty" never merges a leaf that still has keys.`;
      }
      return (
        `Neither sibling can spare a key, so leaf ${frame.other} is merged into leaf ${frame.page} ` +
        `(now ${keysOf(page)} keys). Separator ${k} is dropped from the parent: it only routed between the two.`
      );
    case 'MergeInner':
      if (k === null || k === undefined) {
        return `Inner page ${frame.other} lost its last child, so it leaves the tree too; its parent ${frame.page} then drops the pointer to it.`;
      }
      return (
        `Inner page ${frame.other} is merged into ${frame.page}; separator ${k} is pulled down from the parent ` +
        `between their keys (the reverse of a move up).`
      );
    case 'RootCollapse':
      return `Root ${frame.page} has no separator left, only one child, so page ${frame.other} becomes the root. Height is now ${tree.height}.`;
    case 'PageFree':
      return `Page ${frame.page} goes on the tree's free list; the next split reuses it.`;
    case 'Done': {
      const verb = op.type === 'erase' ? 'Erased' : 'Inserted';
      const last = ctx.frames?.[ctx.frames.length - 2];
      let tail = '';
      if (last && (last.kind === 'LeafSplit' || last.kind === 'InnerSplit')) {
        tail = ` The parent took separator ${last.key} and now points at page ${last.other}.`;
      }
      return `${verb} ${op.key}. The tree has ${tree.size} keys on ${tree.pages.length} pages, height ${tree.height}.${tail}`;
    }
    default:
      return `${frame.kind} on page ${frame.page}.`;
  }
}

function cap(word: string): string {
  return word.charAt(0).toUpperCase() + word.slice(1);
}

// A short label for the step list.
export function label(frame: Pick<Frame, 'kind' | 'page'>): string {
  const names: Record<string, string> = {
    Descend: 'Descend',
    LeafInsert: 'Insert into leaf',
    LeafUpdate: 'Update',
    LeafErase: 'Remove from leaf',
    LeafSplit: 'Leaf split',
    InnerSplit: 'Inner split',
    NewRoot: 'New root',
    BorrowFromLeft: 'Borrow from left',
    BorrowFromRight: 'Borrow from right',
    MergeLeaves: 'Merge leaves',
    MergeInner: 'Merge inner pages',
    RootCollapse: 'Root collapse',
    PageFree: 'Free page',
    Done: 'Done',
  };
  const name = names[frame.kind] ?? frame.kind;
  return frame.kind === 'Done' ? name : `${name}, page ${frame.page}`;
}
