// The visualizer's state machine, outside React: it owns the C++ session, the list of operations
// (what a link replays) and the step player, and publishes an immutable View after every change
// (React reads it with useSyncExternalStore). The wasm module is passed in, so Node tests drive
// the real engine without a browser.

import { encodeState, MAX_OPS, decodeState } from './url_state.ts';
import { Player, type Position } from './player.ts';
import { findScenario } from './scenarios.ts';
import type { Frame, Op, OpResult, PageSize, Policy, Snapshot } from './types.ts';

export type Speed = 'slow' | 'normal' | 'fast';
// Time per step, and how long a key takes to travel within it (see the motion tokens in styles/tokens.css).
export const STEP_MS: Record<Speed, number> = { slow: 3000, normal: 1500, fast: 700 };
export const MOVE_MS: Record<Speed, number> = { slow: 1400, normal: 850, fast: 400 };

export interface Session {
  insert(key: number): string;
  erase(key: number): string;
  state(): string;
  delete(): void;
}

export interface EngineModule {
  Session: new (pageSize: number, policy: string) => Session;
}

export interface Message {
  text: string;
  tone: 'info' | 'error';
  link?: string; // a link that reproduces a crash
}

export interface View {
  status: 'loading' | 'ready' | 'failed';
  pageSize: PageSize;
  policy: Policy;
  speed: Speed;
  playing: boolean;
  frame: Frame | null; // null: nothing has happened yet, draw `tree`
  pos: Position | null;
  tree: Snapshot | null; // the tree on screen
  message: Message | null;
  opCount: number;
  scenario: string | null;
  canPrev: boolean;
  canNext: boolean;
}

export interface ControllerOptions {
  createModule: () => Promise<EngineModule>;
  onUrl?: (search: string) => void;
  random?: () => number;
}

export class Controller {
  private readonly options: ControllerOptions;
  private module: EngineModule | null = null;
  private session: Session | null = null;
  private readonly player: Player;
  private readonly listeners = new Set<() => void>();
  private ops: Op[] = [];
  private view: View;
  private shown: { frame: Frame; pos: Position } | null = null;

  constructor(options: ControllerOptions) {
    this.options = options;
    this.player = new Player((frame, pos) => {
      this.shown = { frame, pos };
      this.publish();
    });
    this.player.onStop = () => this.publish();
    this.view = {
      status: 'loading', pageSize: 128, policy: 'eager', speed: 'normal', playing: false, frame: null, pos: null,
      tree: null, message: null, opCount: 0, scenario: null, canPrev: false, canNext: false,
    };
  }

  // ---- store protocol (useSyncExternalStore) ----
  subscribe = (fn: () => void): (() => void) => {
    this.listeners.add(fn);
    return () => this.listeners.delete(fn);
  };

  getView = (): View => this.view;

  private publish(patch: Partial<View> = {}): void {
    const base = { ...this.view, ...patch };
    const shown = this.shown;
    const p = this.player;
    this.view = {
      ...base,
      playing: p.busy,
      frame: shown?.frame ?? null,
      pos: shown?.pos ?? null,
      tree: shown?.frame.tree ?? (this.session ? (JSON.parse(this.session.state()) as Snapshot) : null),
      opCount: this.ops.length,
      canPrev: p.opIndex > 0 || p.stepIndex > 0,
      canNext: p.opIndex >= 0 && !p.atEnd(),
    };
    for (const fn of this.listeners) fn();
  }

  // Set by recover(): the batch that hit the crash must not overwrite the crash report with
  // its own message ("Replayed ...", a story's blurb, link errors).
  private crashed = false;

  private say(text: string, tone: Message['tone'] = 'info', link?: string): void {
    this.view = { ...this.view, message: text === '' ? null : { text, tone, ...(link ? { link } : {}) } };
  }

  // ---- lifecycle ----
  async start(search: string): Promise<void> {
    const decoded = decodeState(search);
    try {
      this.module = await this.options.createModule();
    } catch (error) {
      console.error(error);
      this.say('The tree engine (WebAssembly) did not load. Reload the page; if it keeps failing, the build is missing web/wasm.', 'error');
      this.publish({ status: 'failed' });
      return;
    }
    this.view = { ...this.view, pageSize: decoded.pageSize, policy: decoded.policy, status: 'ready' };
    this.freshSession();
    this.crashed = false;
    for (const op of decoded.ops) this.run(op, false);
    this.player.jumpToEnd();
    if (decoded.errors.length > 0 && !this.crashed) this.say(`Parts of the link were skipped: ${decoded.errors.join('; ')}.`, 'error');
    this.syncUrl();
    this.publish();
  }

  private freshSession(): void {
    try {
      this.session?.delete();
    } catch {
      /* the instance may be dead after an abort */
    }
    this.session = new this.module!.Session(this.view.pageSize, this.view.policy);
  }

  // A link replays at most MAX_OPS operations (url_state.ts). Past that the address bar no
  // longer reproduces the tree, and the sender is told so instead of finding out from the
  // receiver.
  private syncUrl(): void {
    this.options.onUrl?.(encodeState({ pageSize: this.view.pageSize, policy: this.view.policy, ops: this.ops }));
    if (this.ops.length > MAX_OPS && this.view.message === null) {
      this.say(`The link holds the first ${MAX_OPS} operations only, so it no longer reproduces this tree. Reset to start a new link.`);
    }
  }

  private call(op: Op): OpResult {
    const s = this.session!;
    return JSON.parse(op.type === 'erase' ? s.erase(op.key) : s.insert(op.key)) as OpResult;
  }

  // One operation on the C++ tree. animate=false only records it (link replay, scenario setup).
  private run(op: Op, animate: boolean): OpResult | null {
    if (!this.session) return null;
    let result: OpResult;
    try {
      result = this.call(op);
    } catch (error) {
      this.recover(op, error);
      return null;
    }
    if (!result.valid) this.say(`The tree failed validation after ${op.type} ${op.key}. This is a bug in the C++ tree.`, 'error');
    switch (result.outcome) {
      case 'Duplicate':
        if (animate) this.say(`Key ${op.key} is already in the tree, so nothing changes.`);
        return result;
      case 'Absent':
        if (animate) this.say(`Key ${op.key} is not in the tree, so there is nothing to delete.`);
        return result;
      case 'Rejected':
        if (animate) this.say(op.key > 9999 ? 'Keys go up to 9999.' : `The tree is full at ${MAX_OPS} keys. Delete some keys or reset it.`, 'error');
        return result;
      default:
        break;
    }
    this.ops.push(op);
    if (animate) {
      // A new operation always plays from its first step, even if the viewer was browsing back.
      if (!this.player.playing && this.player.history.length > 0 && !this.player.atEnd()) this.player.jumpToEnd();
      this.player.load(op, result);
      this.player.play(STEP_MS[this.view.speed]);
    } else {
      this.player.history.push({ op, result });
    }
    return result;
  }

  // The C++ tree hit an assertion (an abort in wasm): report it with a link that reproduces it,
  // then rebuild the tree from the operations that worked.
  //
  // The aborted instance is dropped at once (session = null), so the rest of a batch (a link
  // replay, a config change, a story) runs no more operations on a tree stopped half way.
  private recover(op: Op, error: unknown): void {
    console.error(error);
    const link = `?${encodeState({ pageSize: this.view.pageSize, policy: this.view.policy, ops: [...this.ops, op] })}`;
    this.say('The C++ tree hit an internal assertion. This is a bug; the link reproduces it.', 'error', link);
    this.crashed = true;
    this.session = null;
    this.options
      .createModule()
      .then((module) => {
        this.module = module;
        this.freshSession();
        for (const done of this.ops) this.call(done);
      })
      .catch((again: unknown) => {
        console.error(again);
        this.session = null;
        this.say('The C++ tree hit an internal assertion and could not be rebuilt. Reload the page; the link reproduces the bug.', 'error', link);
        this.view = { ...this.view, status: 'failed' };
      })
      .finally(() => this.publish());
  }

  // ---- actions ----
  insert(key: number): void {
    this.say('');
    this.view = { ...this.view, scenario: null };
    this.run({ type: 'insert', key }, true);
    this.syncUrl();
    this.publish();
  }

  erase(key: number): void {
    this.say('');
    this.view = { ...this.view, scenario: null };
    this.run({ type: 'erase', key }, true);
    this.syncUrl();
    this.publish();
  }

  // Inserts n keys from 0 to 999 that are not in the tree yet.
  insertRandom(n: number): void {
    if (!this.session) return;
    this.say('');
    this.view = { ...this.view, scenario: null };
    const tree = JSON.parse(this.session.state()) as Snapshot;
    const present = new Set(tree.pages.filter((p) => p.level === 0).flatMap((p) => p.keys));
    const rnd = this.options.random ?? Math.random;
    let added = 0;
    for (let tries = 0; added < n && tries < 400; ++tries) {
      const key = Math.floor(rnd() * 1000);
      if (present.has(key)) continue;
      present.add(key);
      const result = this.run({ type: 'insert', key }, true);
      if (result === null || result.outcome === 'Rejected') break;
      added += 1;
    }
    this.syncUrl();
    this.publish();
  }

  reset(): void {
    if (!this.module) return;
    this.player.clear();
    this.ops = [];
    this.shown = null;
    this.freshSession();
    this.say('');
    this.view = { ...this.view, scenario: null };
    this.syncUrl();
    this.publish();
  }

  // A new page size or merge policy: the same operations, replayed on a fresh tree.
  setConfig(pageSize: PageSize, policy: Policy): void {
    if (!this.module) return;
    const ops = this.ops;
    this.player.clear();
    this.ops = [];
    this.shown = null;
    this.view = { ...this.view, pageSize, policy, scenario: null };
    this.freshSession();
    this.crashed = false;
    for (const op of ops) this.run(op, false);
    this.player.jumpToEnd();
    if (!this.crashed) {
      this.say(ops.length > 0 ? `Replayed ${ops.length} operations on ${pageSize}-byte pages, ${policy === 'eager' ? 'Eager' : 'Only when empty'} merging.` : '');
    }
    this.syncUrl();
    this.publish();
  }

  runScenario(id: string): void {
    const s = findScenario(id);
    if (!s || !this.module) return;
    this.player.clear();
    this.ops = [];
    this.shown = null;
    this.view = { ...this.view, pageSize: s.pageSize, policy: s.policy, scenario: s.id };
    this.freshSession();
    this.crashed = false;
    for (const op of s.setup) this.run(op, false);
    this.player.jumpToEnd();
    if (!this.crashed) this.say(s.blurb);
    for (const op of s.ops) this.run(op, true);
    this.syncUrl();
    this.publish();
  }

  setSpeed(speed: Speed): void {
    this.view = { ...this.view, speed };
    if (this.player.playing) {
      this.player.pause();
      this.player.play(STEP_MS[speed]);
    }
    this.publish();
  }

  play(): void {
    if (this.player.atEnd() && this.player.history.length > 0) this.player.seek(this.player.opIndex, 0);
    this.player.play(STEP_MS[this.view.speed]);
    this.publish();
  }

  pause(): void {
    this.player.pause();
    this.publish();
  }

  togglePlay(): void {
    if (this.player.busy) this.pause();
    else this.play();
  }

  next(): void {
    this.pause();
    this.player.next();
    this.publish();
  }

  prev(): void {
    this.pause();
    this.player.prev();
    this.publish();
  }

  seek(opIndex: number, stepIndex: number): void {
    this.pause();
    this.player.seek(opIndex, stepIndex);
    this.publish();
  }

  dismissMessage(): void {
    this.say('');
    this.publish();
  }
}
