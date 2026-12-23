// The Emscripten module built by tools/viz (MODULARIZE + EXPORT_ES6) into web/wasm/.
declare module '*/bptree_viz.mjs' {
  const createBptreeViz: () => Promise<import('./lib/controller.ts').EngineModule>;
  export default createBptreeViz;
}
