import { scenarios } from '../lib/scenarios.ts';
import { OP_LEGEND, opFamily } from '../lib/ops.ts';

interface Props {
  active: string | null;
  disabled: boolean;
  onRun: (id: string) => void;
}

export function ScenarioCards({ active, disabled, onRun }: Props) {
  return (
    <section className="stories" aria-labelledby="stories-title">
      <div className="stories-head">
        <h2 id="stories-title">Things to watch</h2>
        <ul className="legend" aria-label="Colour key">
          {OP_LEGEND.map((o) => (
            <li key={o.id} className={`op-${o.id}`}>
              <span className="swatch" aria-hidden="true" />
              {o.name}
            </li>
          ))}
        </ul>
      </div>
      <div className="cards">
        {scenarios.map((s) => (
          <button key={s.id} type="button" className={`card${active === s.id ? ' active' : ''}`} disabled={disabled} onClick={() => onRun(s.id)} aria-pressed={active === s.id}>
            <span className={`card-dot op-${opFamily(s.expect)}`} aria-hidden="true" />
            <span className="card-title">{s.title}</span>
            <span className="card-blurb">{s.blurb}</span>
            <span className="card-meta">
              {s.pageSize} B pages, {s.policy === 'eager' ? 'Eager' : 'Only when empty'}
            </span>
          </button>
        ))}
      </div>
    </section>
  );
}
