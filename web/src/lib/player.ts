// The step player. Every operation becomes a short story: its steps (from the C++ trace) and a
// final "Done" frame with the tree after the operation. The player keeps the history of all
// operations, so Back can step from the start of one operation into the end of the one before.
//
// Operations that arrive while a story is playing are queued: load() only appends to the
// history, and the running playback moves on to them when the current story ends. The C++ call
// has already happened; only the drawing waits. Two stories interleaved on screen would show a
// tree that never existed.
//
// The player knows nothing about the DOM: show(frame, position) draws. Tests pass a fake show
// and a fake timer.

import type { Entry, Frame, Op, OpResult, Snapshot } from './types.ts';

export interface Position {
  opIndex: number;
  stepIndex: number;
  total: number;
  frames: Frame[];
  entry: Entry;
  previousTree: Snapshot | null;
}

type Timer = ReturnType<typeof globalThis.setTimeout>;

export interface PlayerTimers {
  setTimer?: (fn: () => void, ms: number) => Timer;
  clearTimer?: (id: Timer) => void;
}

export class Player {
  readonly show: (frame: Frame, pos: Position) => void;
  private readonly setTimer: (fn: () => void, ms: number) => Timer;
  private readonly clearTimer: (id: Timer) => void;
  history: Entry[] = [];
  opIndex = -1;
  stepIndex = 0;
  private timer: Timer | null = null;
  ms = 1500;

  // The timer functions are wrapped: a bare setTimeout called as this.setTimer() throws
  // "Illegal invocation" in browsers (it must be called on the global object).
  constructor(show: (frame: Frame, pos: Position) => void, timers: PlayerTimers = {}) {
    this.show = show;
    this.setTimer = timers.setTimer ?? ((fn, ms) => globalThis.setTimeout(fn, ms));
    this.clearTimer = timers.clearTimer ?? ((id) => globalThis.clearTimeout(id));
  }

  // The frames of one operation: its steps, then the final tree.
  static frames(entry: Entry): Frame[] {
    const steps: Frame[] = entry.result.steps.map((s) => ({ ...s, done: false }));
    steps.push({ kind: 'Done', page: null, other: null, key: entry.op.key, tree: entry.result.final, done: true });
    return steps;
  }

  get playing(): boolean {
    return this.timer !== null;
  }

  // Playing and not yet at the last frame of the last operation.
  get busy(): boolean {
    return this.playing && !this.atEnd();
  }

  total(opIndex = this.opIndex): number {
    const entry = this.history[opIndex];
    return entry === undefined ? 0 : Player.frames(entry).length;
  }

  // An empty history is at its end too: there is nothing to play, so play() starts no timer.
  atEnd(): boolean {
    return this.history.length === 0 || (this.opIndex === this.history.length - 1 && this.stepIndex === this.total() - 1);
  }

  // Adds an operation. If nothing is playing and the player was idle at the end, the new
  // operation is shown from its first step; if a story is playing it waits in the queue.
  load(op: Op, result: OpResult): void {
    const wasAtEnd = this.opIndex < 0 || this.atEnd();
    this.history.push({ op, result });
    if (!this.playing && wasAtEnd) {
      this.opIndex = this.history.length - 1;
      this.stepIndex = 0;
      this.render();
    }
  }

  // Drops the history (Reset, or a new scenario).
  clear(): void {
    this.pause();
    this.history = [];
    this.opIndex = -1;
    this.stepIndex = 0;
  }

  // Jumps to the last frame of the last operation without playing (link replay).
  jumpToEnd(): void {
    this.pause();
    if (this.history.length === 0) return;
    this.opIndex = this.history.length - 1;
    this.stepIndex = this.total() - 1;
    this.render();
  }

  seek(opIndex: number, stepIndex: number): void {
    if (opIndex < 0 || opIndex >= this.history.length) return;
    this.opIndex = opIndex;
    this.stepIndex = Math.max(0, Math.min(stepIndex, this.total() - 1));
    this.render();
  }

  next(): boolean {
    if (this.opIndex < 0) return false;
    if (this.stepIndex < this.total() - 1) {
      this.stepIndex += 1;
    } else if (this.opIndex < this.history.length - 1) {
      this.opIndex += 1;
      this.stepIndex = 0;
    } else {
      return false;
    }
    this.render();
    return true;
  }

  prev(): boolean {
    if (this.opIndex < 0) return false;
    if (this.stepIndex > 0) {
      this.stepIndex -= 1;
    } else if (this.opIndex > 0) {
      this.opIndex -= 1;
      this.stepIndex = this.total() - 1;
    } else {
      return false;
    }
    this.render();
    return true;
  }

  // Steps forward every `ms` until the last frame of the last operation, including any that are
  // loaded while it plays.
  play(ms = this.ms): void {
    this.ms = ms;
    if (this.playing) return;
    // The next tick is scheduled before stepping, so the frame drawn by next() sees the player
    // as still playing (show() reads `busy`).
    const tick = () => {
      this.timer = this.setTimer(tick, this.ms);
      this.next();
      if (this.atEnd()) {
        this.pause();
        this.onStop?.();
      }
    };
    if (this.atEnd()) return;
    this.timer = this.setTimer(tick, this.ms);
  }

  // Called when playback reaches the end by itself (not on pause()).
  onStop: (() => void) | null = null;

  pause(): void {
    if (this.timer !== null) this.clearTimer(this.timer);
    this.timer = null;
  }

  current(): { entry: Entry; frames: Frame[]; frame: Frame } | null {
    const entry = this.history[this.opIndex];
    if (entry === undefined) return null;
    const frames = Player.frames(entry);
    const frame = frames[this.stepIndex];
    return frame === undefined ? null : { entry, frames, frame };
  }

  render(): void {
    const cur = this.current();
    if (cur === null) return;
    this.show(cur.frame, {
      opIndex: this.opIndex,
      stepIndex: this.stepIndex,
      total: cur.frames.length,
      frames: cur.frames,
      entry: cur.entry,
      previousTree: this.previousTree(),
    });
  }

  // The tree before the current frame: the frame before it, or the end of the operation before
  // (for the first frame), or null at the very start.
  previousTree(): Snapshot | null {
    const entry = this.history[this.opIndex];
    if (entry === undefined) return null;
    if (this.stepIndex > 0) return Player.frames(entry)[this.stepIndex - 1]?.tree ?? null;
    return this.history[this.opIndex - 1]?.result.final ?? null;
  }
}
