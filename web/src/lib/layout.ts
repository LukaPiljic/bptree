// Where everything goes, derived only from a snapshot. Pure, so Node tests it.
//
// Pages are drawn to scale: every page of a tree has the same width (every page has the same
// size), and the header band takes its true share (32 of 128 or 256 bytes). Leaves have one slot
// per entry they can hold; inner pages interleave child pointers with keys, as they route.
//
// Keys get stable ids so the canvas can move the same element from one frame to the next:
// a leaf key is "L<key>" (keys are unique in the leaves), a separator is "I<key>" (unique among
// inner pages). A key that moves from one page to another keeps its id and slides.

import type { PageView, Snapshot } from './types.ts';

export const HEADER_BYTES = 32;
export const ENTRY_BYTES = 16;
export const PAGE_H = 46;
const GAP = 26;
const ROW_H = 116;
const PAD = 30;
const TOP = 26; // room for the "root" label
const POINTER_RATIO = 0.36;

export interface Geometry {
  bytes: number;
  width: number;
  header: number;
  leafSlot: number;
  key: number;
  pointer: number;
  tail: number;
  tailBytes: number;
}

export function geometry(snap: Pick<Snapshot, 'leaf_capacity' | 'inner_capacity'>): Geometry {
  const bytes = HEADER_BYTES + snap.leaf_capacity * ENTRY_BYTES;
  const width = bytes <= 128 ? 310 : 580;
  const scale = width / bytes;
  const header = HEADER_BYTES * scale;
  const leafSlot = (width - header) / snap.leaf_capacity;
  const cap = snap.inner_capacity;
  const tailBytes = bytes - HEADER_BYTES - cap * 8 - (cap + 1) * 8;
  const tail = tailBytes * scale;
  const key = (width - header - tail) / (cap + POINTER_RATIO * (cap + 1));
  return { bytes, width, header, leafSlot, key, pointer: key * POINTER_RATIO, tail, tailBytes };
}

export const pointerX = (g: Geometry, i: number) => g.header + i * (g.key + g.pointer);
export const keyX = (g: Geometry, i: number) => pointerX(g, i) + g.pointer;

export interface PlacedPage {
  id: number;
  x: number;
  y: number;
  page: PageView;
  leaf: boolean;
  orphan: boolean; // no page points at it yet (a split half before its parent knows it)
}

export interface PlacedKey {
  id: string;
  key: number;
  pageId: number;
  x: number; // left edge of the key's cell
  y: number;
  w: number;
}

export interface PlacedEdge {
  id: string;
  from: number;
  to: number;
  d: string;
}

export interface Layout {
  g: Geometry;
  pages: Map<number, PlacedPage>;
  keys: PlacedKey[];
  edges: PlacedEdge[];
  chain: PlacedEdge[];
  width: number;
  height: number;
}

export function layout(snap: Snapshot): Layout {
  const g = geometry(snap);
  const byId = new Map(snap.pages.map((p) => [p.id, p]));
  const reached = new Set<number>();
  const leaves: number[] = [];

  const visit = (id: number) => {
    const page = byId.get(id);
    if (!page || reached.has(id)) return;
    reached.add(id);
    if (page.level === 0) leaves.push(id);
    else for (const c of page.children ?? []) visit(c);
  };
  visit(snap.root);

  // Leaves no parent reaches yet go after their left neighbour in the leaf chain.
  let pending = snap.pages.filter((p) => p.level === 0 && !reached.has(p.id));
  for (let round = 0; pending.length > 0 && round <= snap.pages.length; ++round) {
    const rest: PageView[] = [];
    for (const p of pending) {
      const at = p.prev === null || p.prev === undefined ? -1 : leaves.indexOf(p.prev);
      if (at >= 0) leaves.splice(at + 1, 0, p.id);
      else rest.push(p);
    }
    if (rest.length === pending.length) {
      for (const p of rest) leaves.push(p.id);
      break;
    }
    pending = rest;
  }

  const xs = new Map<number, number>();
  leaves.forEach((id, i) => xs.set(id, i * (g.width + GAP)));

  const maxLevel = Math.max(0, ...snap.pages.map((p) => p.level));
  for (let level = 1; level <= maxLevel; ++level) {
    const row = snap.pages.filter((p) => p.level === level);
    for (const page of row) {
      const centres = (page.children ?? []).filter((c) => xs.has(c)).map((c) => (xs.get(c) ?? 0) + g.width / 2);
      const centre = centres.length > 0 ? (Math.min(...centres) + Math.max(...centres)) / 2 : g.width / 2;
      xs.set(page.id, centre - g.width / 2);
    }
    const placed = row.map((p) => p.id).sort((a, b) => (xs.get(a) ?? 0) - (xs.get(b) ?? 0));
    for (let i = 1; i < placed.length; ++i) {
      const min = (xs.get(placed[i - 1]!) ?? 0) + g.width + GAP;
      if ((xs.get(placed[i]!) ?? 0) < min) xs.set(placed[i]!, min);
    }
  }

  const pointedAt = new Set(snap.pages.flatMap((p) => (p.level > 0 ? p.children ?? [] : [])));
  const minX = Math.min(...xs.values());
  const pages = new Map<number, PlacedPage>();
  let width = 0;
  for (const page of snap.pages) {
    if (!xs.has(page.id)) continue;
    const x = (xs.get(page.id) ?? 0) - minX + PAD;
    const y = PAD + TOP + (maxLevel - page.level) * ROW_H;
    pages.set(page.id, {
      id: page.id, x, y, page, leaf: page.level === 0,
      orphan: page.id !== snap.root && !pointedAt.has(page.id),
    });
    width = Math.max(width, x + g.width + PAD);
  }
  const height = PAD * 2 + TOP + maxLevel * ROW_H + PAGE_H;

  const keys: PlacedKey[] = [];
  const seen = new Set<string>();
  for (const p of pages.values()) {
    p.page.keys.forEach((key, i) => {
      let id = `${p.leaf ? 'L' : 'I'}${key}`;
      if (seen.has(id)) id = `${id}@${p.id}`; // never expected; keeps React keys unique anyway
      seen.add(id);
      const x = p.x + (p.leaf ? g.header + i * g.leafSlot : keyX(g, i));
      keys.push({ id, key, pageId: p.id, x, y: p.y, w: p.leaf ? g.leafSlot : g.key });
    });
  }

  const edges: PlacedEdge[] = [];
  const chain: PlacedEdge[] = [];
  for (const p of pages.values()) {
    if (!p.leaf) {
      (p.page.children ?? []).forEach((c, i) => {
        const child = pages.get(c);
        if (!child) return;
        const x1 = p.x + pointerX(g, i) + g.pointer / 2;
        const y1 = p.y + PAGE_H;
        const x2 = child.x + g.width / 2;
        const y2 = child.y;
        const my = (y1 + y2) / 2;
        edges.push({ id: `${p.id}-${c}`, from: p.id, to: c, d: `M${x1},${y1} C${x1},${my} ${x2},${my} ${x2},${y2}` });
      });
    } else if (p.page.next !== null && p.page.next !== undefined && pages.has(p.page.next)) {
      const n = pages.get(p.page.next)!;
      const y = p.y + PAGE_H / 2;
      chain.push({ id: `${p.id}>${n.id}`, from: p.id, to: n.id, d: `M${p.x + g.width + 3},${y} L${n.x - 4},${n.y + PAGE_H / 2}` });
    }
  }

  return { g, pages, keys, edges, chain, width, height };
}

// How big to draw a layout in a box: as large as fits (up to `max`), never below `min`
// (the canvas scrolls instead).
export function fitScale(width: number, height: number, boxW: number, boxH: number, min = 0.45, max = 1.3): number {
  if (width <= 0 || height <= 0 || boxW <= 0 || boxH <= 0) return 1;
  return Math.max(min, Math.min(max, boxW / width, boxH / height));
}
