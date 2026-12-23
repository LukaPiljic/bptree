import { useEffect, useSyncExternalStore } from 'react';
import { Controller, type View } from './lib/controller.ts';
import { createModule } from './engine.ts';

// One controller for the page. The address bar always holds the tree (ps, mp, ops), so a copied
// link replays it.
export const controller = new Controller({
  createModule,
  onUrl: (search) => history.replaceState(null, '', `${location.pathname}?${search}`),
});

let started = false;

export function useController(): View {
  useEffect(() => {
    if (!started) {
      started = true;
      void controller.start(location.search);
    }
  }, []);
  return useSyncExternalStore(controller.subscribe, controller.getView);
}
