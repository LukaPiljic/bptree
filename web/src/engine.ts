// Loads the C++ tree, compiled to WebAssembly by `cmake --workflow --preset wasm` (web/build.sh).
// Each call makes a fresh instance: after a C++ assertion the old one is dead.

import type { EngineModule } from './lib/controller.ts';

export async function createModule(): Promise<EngineModule> {
  const { default: createBptreeViz } = await import('../wasm/bptree_viz.mjs');
  return createBptreeViz();
}
