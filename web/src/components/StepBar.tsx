import { useEffect, type KeyboardEvent as ReactKeyboardEvent } from 'react';
import { explain, label } from '../lib/explain.ts';
import type { Speed, View } from '../lib/controller.ts';
import { opFamily } from '../lib/ops.ts';

interface Props {
  view: View;
  onPrev: () => void;
  onNext: () => void;
  onToggle: () => void;
  onSpeed: (s: Speed) => void;
  onDismiss: () => void;
}

const SPEEDS: ReadonlyArray<{ id: Speed; name: string; hint: string }> = [
  { id: 'slow', name: 'Slow', hint: '3 s per step' },
  { id: 'normal', name: 'Normal', hint: '1.5 s per step' },
  { id: 'fast', name: 'Fast', hint: '0.7 s per step' },
];

function isTyping(target: EventTarget | null): boolean {
  return target instanceof HTMLElement && (target.isContentEditable || ['INPUT', 'SELECT', 'TEXTAREA'].includes(target.tagName));
}

// Inside the speed radio group the arrow keys belong to the group (they change the speed).
function inRadioGroup(target: EventTarget | null): boolean {
  return target instanceof HTMLElement && target.closest('[role="radiogroup"]') !== null;
}

export function StepBar({ view, onPrev, onNext, onToggle, onSpeed, onDismiss }: Props) {
  const { frame, pos } = view;

  // Arrow keys step, space plays/pauses, unless the visitor is typing.
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      if (isTyping(e.target) || e.altKey || e.ctrlKey || e.metaKey) return;
      if (inRadioGroup(e.target) && e.key.startsWith('Arrow')) return;
      if (e.key === 'ArrowLeft') onPrev();
      else if (e.key === 'ArrowRight') onNext();
      else if (e.key === ' ' && !(e.target instanceof HTMLButtonElement)) {
        e.preventDefault();
        onToggle();
      } else return;
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [onPrev, onNext, onToggle]);

  let caption: string;
  let title: string;
  if (view.status === 'loading') {
    title = 'Loading';
    caption = 'Loading the C++ tree (WebAssembly)…';
  } else if (!frame || !pos) {
    title = 'Empty tree';
    caption = 'An empty tree is a single leaf page, which is also the root. Type a key and press Insert, or pick a story below.';
  } else {
    title = `${pos.entry.op.type === 'erase' ? 'Delete' : 'Insert'} ${pos.entry.op.key}`;
    caption = explain(frame, {
      op: pos.entry.op,
      previousTree: pos.previousTree,
      policy: view.policy,
      frames: pos.frames,
      stepIndex: pos.stepIndex,
    });
  }
  const fam = frame ? opFamily(frame.kind) : 'done';

  // A radio group: one tab stop (the checked speed), arrows move the choice and the focus.
  const onSpeedKey = (e: ReactKeyboardEvent<HTMLDivElement>) => {
    const step = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0;
    if (step === 0) return;
    e.preventDefault();
    const at = SPEEDS.findIndex((s) => s.id === view.speed);
    const to = (at + step + SPEEDS.length) % SPEEDS.length;
    const next = SPEEDS[to];
    if (!next) return;
    onSpeed(next.id);
    (e.currentTarget.children[to] as HTMLElement | undefined)?.focus();
  };

  return (
    <section className="stepbar" aria-label="Steps">
      <div className="transport">
        <button type="button" className="btn icon" onClick={onPrev} disabled={!view.canPrev} aria-label="Previous step" title="Previous step (←)">
          <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M15 5l-7 7 7 7" /></svg>
        </button>
        <button type="button" className="btn icon play" onClick={onToggle} disabled={view.opCount === 0} aria-label={view.playing ? 'Pause' : 'Play'} title={view.playing ? 'Pause (space)' : 'Play (space)'}>
          {view.playing ? (
            <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M8 5v14M16 5v14" /></svg>
          ) : (
            <svg viewBox="0 0 24 24" aria-hidden="true" className="fill"><path d="M7 4.5v15l12.5-7.5z" /></svg>
          )}
        </button>
        <button type="button" className="btn icon" onClick={onNext} disabled={!view.canNext} aria-label="Next step" title="Next step (→)">
          <svg viewBox="0 0 24 24" aria-hidden="true"><path d="M9 5l7 7-7 7" /></svg>
        </button>
        <div className="speed" role="radiogroup" aria-label="Speed" onKeyDown={onSpeedKey}>
          {SPEEDS.map((s) => (
            <button key={s.id} type="button" role="radio" aria-checked={view.speed === s.id} tabIndex={view.speed === s.id ? 0 : -1} className={view.speed === s.id ? 'on' : ''} onClick={() => onSpeed(s.id)} title={s.hint}>
              {s.name}
            </button>
          ))}
        </div>
      </div>

      <div className="caption" aria-live="polite">
        <p className="step-title">
          <span>{title}</span>
          {frame && pos && (
            <>
              <span className={`tag op-${fam}`}>{frame.kind === 'Done' ? 'Result' : label(frame)}</span>
              <span className="count">
                step {pos.stepIndex + 1} of {pos.total}
              </span>
            </>
          )}
        </p>
        <p className="step-text">{caption}</p>
        {view.message && (
          <p className={`message ${view.message.tone}`} role={view.message.tone === 'error' ? 'alert' : undefined}>
            {view.message.text}
            {view.message.link && (
              <>
                {' '}
                <a href={view.message.link}>Open the link</a>.
              </>
            )}
            <button type="button" className="dismiss" onClick={onDismiss} aria-label="Dismiss message">
              ×
            </button>
          </p>
        )}
      </div>
    </section>
  );
}
