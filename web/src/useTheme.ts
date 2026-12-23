import { useCallback, useEffect, useState } from 'react';

export type Mode = 'dark' | 'light';
const KEY = 'bptree-theme';

// The theme follows the system until the visitor picks one; the pick is remembered. index.html
// sets data-mode before the first paint, so there is no flash.
function stored(): Mode | null {
  try {
    const v = localStorage.getItem(KEY);
    return v === 'dark' || v === 'light' ? v : null;
  } catch {
    return null;
  }
}

const system = (): Mode => (matchMedia('(prefers-color-scheme: light)').matches ? 'light' : 'dark');

export function useTheme(): [Mode, () => void] {
  const [mode, setMode] = useState<Mode>(() => stored() ?? system());

  useEffect(() => {
    document.documentElement.dataset.mode = mode;
  }, [mode]);

  useEffect(() => {
    const mq = matchMedia('(prefers-color-scheme: light)');
    const follow = () => {
      if (stored() === null) setMode(system());
    };
    mq.addEventListener('change', follow);
    return () => mq.removeEventListener('change', follow);
  }, []);

  const toggle = useCallback(() => {
    setMode((m) => {
      const next: Mode = m === 'dark' ? 'light' : 'dark';
      try {
        localStorage.setItem(KEY, next);
      } catch {
        /* private mode: the choice lasts for this visit */
      }
      return next;
    });
  }, []);

  return [mode, toggle];
}
