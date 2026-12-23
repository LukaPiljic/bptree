import { useRef, useState, type FormEvent } from 'react';
import { parseKey } from '../lib/input.ts';
import type { PageSize, Policy } from '../lib/types.ts';
import type { Mode } from '../useTheme.ts';

interface Props {
  ready: boolean;
  pageSize: PageSize;
  policy: Policy;
  mode: Mode;
  onInsert: (key: number) => void;
  onErase: (key: number) => void;
  onRandom: (n: number) => void;
  onReset: () => void;
  onConfig: (pageSize: PageSize, policy: Policy) => void;
  onToggleTheme: () => void;
}

const RANDOM_COUNTS = [1, 2, 5, 10] as const;

export function ControlsBar(props: Props) {
  const { ready, pageSize, policy, mode } = props;
  const input = useRef<HTMLInputElement>(null);
  const [error, setError] = useState<string | null>(null);

  const read = (): number | null => {
    const parsed = parseKey(input.current?.value);
    if (!parsed.ok) {
      setError(parsed.reason);
      input.current?.focus();
      return null;
    }
    setError(null);
    return parsed.key;
  };

  const submit = (e: FormEvent) => {
    e.preventDefault();
    const key = read();
    if (key !== null) {
      props.onInsert(key);
      input.current?.select();
    }
  };

  return (
    <form className="controls" onSubmit={submit} aria-label="Tree controls">
      <div className="group key-group">
        <label className="key-field">
          <span className="sr-only">Key (0 to 9999)</span>
          <input
            ref={input}
            type="text"
            inputMode="numeric"
            autoComplete="off"
            placeholder="Key, 0–9999"
            maxLength={5}
            aria-invalid={error !== null}
            aria-describedby={error ? 'key-error' : undefined}
            onInput={() => setError(null)}
          />
        </label>
        <button type="submit" className="btn primary" disabled={!ready}>
          Insert
        </button>
        <button
          type="button"
          className="btn"
          disabled={!ready}
          onClick={() => {
            const key = read();
            if (key !== null) props.onErase(key);
          }}
        >
          Delete
        </button>
        {error && (
          <p id="key-error" className="field-error" role="alert">
            {error}
          </p>
        )}
      </div>

      <div className="group" role="group" aria-label="Insert random keys">
        <span className="group-label">Random</span>
        {RANDOM_COUNTS.map((n) => (
          <button key={n} type="button" className="btn small" disabled={!ready} onClick={() => props.onRandom(n)} aria-label={`Insert ${n} random ${n === 1 ? 'key' : 'keys'}`}>
            +{n}
          </button>
        ))}
      </div>

      <div className="group">
        <label className="select">
          <span className="group-label">Page</span>
          <select value={pageSize} disabled={!ready} onChange={(e) => props.onConfig(Number(e.target.value) as PageSize, policy)}>
            <option value={128}>128 B</option>
            <option value={256}>256 B</option>
          </select>
        </label>
        <label className="select">
          <span className="group-label">Merge</span>
          <select value={policy} disabled={!ready} onChange={(e) => props.onConfig(pageSize, e.target.value as Policy)}>
            <option value="eager">Eager</option>
            <option value="lazy">Only when empty</option>
          </select>
        </label>
      </div>

      <div className="group end">
        <button type="button" className="btn ghost" disabled={!ready} onClick={props.onReset}>
          Reset
        </button>
        <button
          type="button"
          className="btn icon"
          onClick={props.onToggleTheme}
          aria-label={mode === 'dark' ? 'Switch to light theme' : 'Switch to dark theme'}
          title={mode === 'dark' ? 'Light theme' : 'Dark theme'}
        >
          {mode === 'dark' ? (
            <svg viewBox="0 0 24 24" aria-hidden="true">
              <circle cx="12" cy="12" r="4.2" />
              <path d="M12 2.5v2.2M12 19.3v2.2M2.5 12h2.2M19.3 12h2.2M5.3 5.3l1.6 1.6M17.1 17.1l1.6 1.6M5.3 18.7l1.6-1.6M17.1 6.9l1.6-1.6" />
            </svg>
          ) : (
            <svg viewBox="0 0 24 24" aria-hidden="true">
              <path d="M20 14.6A8.2 8.2 0 0 1 9.4 4a8.2 8.2 0 1 0 10.6 10.6Z" />
            </svg>
          )}
        </button>
      </div>
    </form>
  );
}
