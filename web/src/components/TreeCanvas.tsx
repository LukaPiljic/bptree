// The tree, drawn from one snapshot, animated from the snapshot before it.
//
// Pages and keys are separate layers with stable ids (lib/layout.ts), so between two frames the
// same DOM element moves: a key that changes page slides there, a split half slides out of the
// page that split, a separator copied up rises from the leaf key it copies, an inserted key drops
// into its leaf, and an erased key or freed page fades where it was. Positions are CSS transforms
// with a transition of --move (set from the speed); reduced motion turns travel off.

import { useEffect, useLayoutEffect, useMemo, useRef, useState, type CSSProperties, type RefObject } from 'react';
import { fitScale, keyX, layout, PAGE_H, pointerX, type Geometry, type Layout, type PlacedKey, type PlacedPage } from '../lib/layout.ts';
import { opFamily, type OpFamily } from '../lib/ops.ts';
import type { Position } from '../lib/player.ts';
import type { Frame, Snapshot } from '../lib/types.ts';

interface Props {
  tree: Snapshot;
  frame: Frame | null;
  pos: Position | null;
  moveMs: number;
}

interface XY {
  x: number;
  y: number;
}

const at = ({ x, y }: XY) => `translate(${x}px, ${y}px)`;

function useBox(ref: RefObject<HTMLElement | null>): { w: number; h: number } {
  const [box, setBox] = useState({ w: 0, h: 0 });
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    const measure = () => setBox({ w: el.clientWidth, h: el.clientHeight });
    measure();
    const ro = new ResizeObserver(measure);
    ro.observe(el);
    return () => ro.disconnect();
  }, [ref]);
  return box;
}

// On first mount, start at `from` (or invisible) and travel to the target set by React.
function useEnter(ref: RefObject<HTMLElement | null>, from: XY | null, to: XY, fade: boolean): void {
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return;
    el.style.transition = 'none';
    if (from) el.style.transform = at(from);
    if (fade || !from) el.style.opacity = '0';
    void el.offsetWidth; // commit the start state
    el.style.transition = '';
    el.style.transform = at(to);
    el.style.opacity = '';
    // Mount only: later frames move the element through React's style prop.
  }, []);
}

interface PageProps {
  p: PlacedPage;
  g: Geometry;
  cap: number;
  isRoot: boolean;
  classes: string;
  op: OpFamily;
  from: XY | null;
}

function PageBox({ p, g, cap, isRoot, classes, op, from }: PageProps) {
  const ref = useRef<HTMLDivElement>(null);
  useEnter(ref, from, p, from === null);
  const cells = [];
  if (p.leaf) {
    for (let i = 0; i < cap; ++i) {
      cells.push(<span key={i} className={`cell${i < p.page.keys.length ? '' : ' empty'}`} style={{ left: g.header + i * g.leafSlot, width: g.leafSlot }} />);
    }
  } else {
    const used = p.page.children?.length ?? 0;
    for (let i = 0; i <= cap; ++i) {
      cells.push(
        <span key={`p${i}`} className={`ptr${i < used ? ' used' : ''}`} style={{ left: pointerX(g, i), width: g.pointer }} />,
      );
      if (i < cap) {
        cells.push(<span key={`k${i}`} className={`cell${i < p.page.keys.length ? '' : ' empty'}`} style={{ left: keyX(g, i), width: g.key }} />);
      }
    }
    if (g.tail > 0.5) cells.push(<span key="tail" className="tail" style={{ left: g.width - g.tail, width: g.tail }} />);
  }
  const style: CSSProperties = { width: g.width, height: PAGE_H, transform: at(p) };
  return (
    <div ref={ref} className={classes} style={style} data-op={op} data-page={p.id}>
      {isRoot && <span className="root-tag">root</span>}
      <span className="hdr" style={{ width: g.header }}>
        <b>p{p.id}</b>
        <small>
          {p.leaf ? 'leaf' : 'inner'} {p.page.keys.length}/{cap}
        </small>
      </span>
      {cells}
    </div>
  );
}

interface KeyProps {
  k: PlacedKey;
  classes: string;
  from: XY | null;
  fade: boolean;
}

function KeyChip({ k, classes, from, fade }: KeyProps) {
  const ref = useRef<HTMLDivElement>(null);
  useEnter(ref, from, k, fade);
  return (
    <div ref={ref} className={classes} style={{ width: k.w, height: PAGE_H, transform: at(k) }}>
      {k.key}
    </div>
  );
}

export function TreeCanvas({ tree, frame, pos, moveMs }: Props) {
  const canvasRef = useRef<HTMLDivElement>(null);
  const box = useBox(canvasRef);
  const L = useMemo(() => layout(tree), [tree]);

  // The layout drawn before this one: where moving things come from and leaving things stay.
  const pair = useRef<{ from: Layout | null; to: Layout }>({ from: null, to: L });
  if (pair.current.to !== L) pair.current = { from: pair.current.to, to: L };
  const prev = pair.current.from;
  const epoch = useRef(0);
  const lastL = useRef<Layout | null>(null);
  if (lastL.current !== L) {
    lastL.current = L;
    epoch.current += 1;
  }

  const op: OpFamily = frame ? opFamily(frame.kind) : 'done';
  const primary = frame?.page ?? null;
  const secondary = frame?.other ?? null;
  const path = useMemo(() => {
    const s = new Set<number>();
    if (pos) for (let i = 0; i <= pos.stepIndex; ++i) if (pos.frames[i]?.kind === 'Descend') s.add(pos.frames[i]!.page!);
    return s;
  }, [pos]);
  const hotKey = frame && op !== 'done' && op !== 'descend' ? frame.key : null;

  const scale = fitScale(L.width, L.height, box.w - 16, box.h - 16);
  const sw = L.width * scale;
  const sh = L.height * scale;

  // Keep the pages of the step in view on a tree wider than the canvas.
  useEffect(() => {
    const el = canvasRef.current;
    if (!el || el.scrollWidth <= el.clientWidth || primary === null) return;
    const pages = [primary, secondary].map((id) => (id === null ? undefined : L.pages.get(id))).filter((p): p is PlacedPage => !!p);
    if (pages.length === 0) return;
    const left = Math.min(...pages.map((p) => p.x)) * scale;
    const right = Math.max(...pages.map((p) => p.x + L.g.width)) * scale;
    if (left >= el.scrollLeft && right <= el.scrollLeft + el.clientWidth) return;
    const smooth = !matchMedia('(prefers-reduced-motion: reduce)').matches;
    el.scrollTo({ left: (left + right) / 2 - el.clientWidth / 2, behavior: smooth ? 'smooth' : 'auto' });
  }, [L, primary, secondary, scale]);

  const prevKeys = useMemo(() => new Map((prev?.keys ?? []).map((k) => [k.id, k])), [prev]);
  const keyIds = new Set(L.keys.map((k) => k.id));

  // Where a new page comes from: a split half slides out of the page that split; a new root
  // rises from the old root.
  const pageFrom = (id: number): XY | null => {
    if (!prev || prev.pages.has(id)) return null;
    if (op === 'split' && primary !== null && prev.pages.get(primary)) return prev.pages.get(primary)!;
    if (op === 'root' && prev.pages.size > 0) {
      const oldRoot = prev.pages.get([...prev.pages.values()].sort((a, b) => a.y - b.y)[0]!.id)!;
      return { x: oldRoot.x, y: oldRoot.y };
    }
    return null;
  };

  // Where a new key comes from: a separator rises from the leaf key it copies; an inserted key
  // drops in from above its leaf.
  const keyFrom = (k: PlacedKey): { from: XY | null; fade: boolean } => {
    if (!prev || prevKeys.has(k.id)) return { from: null, fade: false };
    const copied = prevKeys.get(`L${k.key}`) ?? L.keys.find((o) => o.id === `L${k.key}`);
    if (k.id.startsWith('I') && copied) return { from: copied, fade: false };
    if (k.id.startsWith('L') && op === 'insert') return { from: { x: k.x, y: k.y - 70 }, fade: true };
    return { from: null, fade: true };
  };

  const pages: PlacedPage[] = [...L.pages.values()];
  const leavingPages: PlacedPage[] = prev ? [...prev.pages.values()].filter((p) => !L.pages.has(p.id)) : [];
  const leavingKeys: PlacedKey[] = prev ? prev.keys.filter((k) => !keyIds.has(k.id)) : [];
  const glass = L.pages.size <= 40;

  const pageClass = (p: PlacedPage) => {
    const c = ['node', p.leaf ? 'leaf' : 'inner'];
    if (p.orphan) c.push('orphan');
    if (path.has(p.id)) c.push('on-path');
    if (p.id === primary && op !== 'done' && op !== 'descend') c.push('marked');
    if (p.id === secondary && op !== 'done') c.push('marked-2');
    return c.join(' ');
  };

  const label = `B+ tree with ${tree.size} keys on ${tree.pages.length} pages, height ${tree.height}.`;

  return (
    <div
      ref={canvasRef}
      className={`canvas${glass ? ' glass' : ''}`}
      style={{ '--move': `${moveMs}ms` } as CSSProperties}
      role="img"
      aria-label={label}
      data-op={op}
    >
      <div className="stage" style={{ width: sw, height: sh }}>
        <div className="scene" style={{ width: L.width, height: L.height, transform: `scale(${scale})` }}>
          <svg key={epoch.current} className="edges" width={L.width} height={L.height} viewBox={`0 0 ${L.width} ${L.height}`} aria-hidden="true">
            {L.edges.map((e) => (
              <path key={e.id} d={e.d} className={path.has(e.from) && path.has(e.to) ? 'edge on-path' : 'edge'} />
            ))}
            {L.chain.map((e) => (
              <path key={e.id} d={e.d} className="chain" />
            ))}
          </svg>
          {/* One list per layer, so an element that starts leaving keeps its DOM node and fades. */}
          {[...leavingPages.map((p) => ({ p, leaving: true })), ...pages.map((p) => ({ p, leaving: false }))].map(({ p, leaving }) => (
            <PageBox
              key={`p${p.id}`}
              p={p}
              g={leaving ? prev!.g : L.g}
              cap={p.leaf ? tree.leaf_capacity : tree.inner_capacity}
              isRoot={!leaving && p.id === tree.root}
              classes={leaving ? `${pageClass(p)} leaving` : pageClass(p)}
              op={op}
              from={leaving ? null : pageFrom(p.id)}
            />
          ))}
          {[...leavingKeys.map((k) => ({ k, leaving: true })), ...L.keys.map((k) => ({ k, leaving: false }))].map(({ k, leaving }) => {
            if (leaving) return <KeyChip key={k.id} k={k} classes="key leaving" from={null} fade={false} />;
            const hot = hotKey !== null && k.key === hotKey && (k.pageId === primary || k.pageId === secondary);
            const { from, fade } = keyFrom(k);
            return <KeyChip key={k.id} k={k} classes={hot ? 'key hot' : k.id.startsWith('I') ? 'key sep' : 'key'} from={from} fade={fade} />;
          })}
        </div>
      </div>
    </div>
  );
}
