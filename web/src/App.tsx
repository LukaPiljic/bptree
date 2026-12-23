import { useCallback } from 'react';
import { ControlsBar } from './components/ControlsBar.tsx';
import { Footer } from './components/Footer.tsx';
import { ScenarioCards } from './components/ScenarioCards.tsx';
import { StepBar } from './components/StepBar.tsx';
import { TreeCanvas } from './components/TreeCanvas.tsx';
import { MOVE_MS } from './lib/controller.ts';
import { controller, useController } from './useController.ts';
import { useTheme } from './useTheme.ts';

export function App() {
  const view = useController();
  const [mode, toggleTheme] = useTheme();
  const ready = view.status === 'ready';

  const prev = useCallback(() => controller.prev(), []);
  const next = useCallback(() => controller.next(), []);
  const toggle = useCallback(() => controller.togglePlay(), []);

  return (
    <div className="app">
      <header className="masthead">
        <h1>
          <img className="mark" src="./favicon.svg" alt="" width="36" height="36" />
          Disk-Oriented B+ Tree and Storage Engine
        </h1>
      </header>

      <ControlsBar
        ready={ready}
        pageSize={view.pageSize}
        policy={view.policy}
        mode={mode}
        onInsert={(k) => controller.insert(k)}
        onErase={(k) => controller.erase(k)}
        onRandom={(n) => controller.insertRandom(n)}
        onReset={() => controller.reset()}
        onConfig={(ps, mp) => controller.setConfig(ps, mp)}
        onToggleTheme={toggleTheme}
      />

      <main className="stage-wrap">
        {view.tree ? (
          <TreeCanvas tree={view.tree} frame={view.frame} pos={view.pos} moveMs={MOVE_MS[view.speed]} />
        ) : (
          <div className="canvas placeholder" aria-busy={view.status === 'loading'}>
            {view.status === 'failed' ? 'The tree engine did not load.' : 'Loading the C++ tree…'}
          </div>
        )}
        <StepBar view={view} onPrev={prev} onNext={next} onToggle={toggle} onSpeed={(s) => controller.setSpeed(s)} onDismiss={() => controller.dismissMessage()} />
      </main>

      <ScenarioCards active={view.scenario} disabled={!ready} onRun={(id) => controller.runScenario(id)} />
      <Footer />
    </div>
  );
}
