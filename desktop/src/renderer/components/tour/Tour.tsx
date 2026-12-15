import { useCallback, useEffect, useLayoutEffect, useState } from 'react';
import { useT } from '../../state/hooks';
import { focusComposer, updateSettings, useStore } from '../../state/store';
import { useUi } from '../../state/ui';

type StepId = 'composer' | 'discuss' | 'mode' | 'members' | 'account';

/** What the pointer shows, in order; side is where the card goes. */
const STEPS: { id: StepId; side: 'above' | 'below' }[] = [
  { id: 'composer', side: 'below' },
  { id: 'discuss', side: 'below' },
  { id: 'mode', side: 'below' },
  { id: 'members', side: 'below' },
  { id: 'account', side: 'above' },
];

const CARD = 300;
const GAP = 18;

interface Place {
  x: number;
  y: number;
  width: number;
  height: number;
}

function find(id: StepId): Element | null {
  const element = document.querySelector(`[data-tour="${id}"]`);
  return element && element.getClientRects().length > 0 ? element : null;
}

/**
 * The first-run guide: a pointer walks over the real window and a small card
 * says what each thing is for. Five short steps; Esc leaves it at any time.
 */
export function Tour() {
  const t = useT();
  const touring = useUi((state) => state.touring);
  const [index, setIndex] = useState(0);
  const [place, setPlace] = useState<Place | null>(null);
  const steps = STEPS.filter((step) => touring && find(step.id));
  const step = steps[index];

  const finish = useCallback(() => {
    useUi.setState({ touring: false });
    void updateSettings({ tourSeen: true });
    focusComposer();
  }, []);

  useEffect(() => {
    if (touring) setIndex(0);
    else setPlace(null);
  }, [touring]);

  useLayoutEffect(() => {
    if (!step) return;
    const measure = () => {
      const box = find(step.id)?.getBoundingClientRect();
      if (box) setPlace({ x: box.x, y: box.y, width: box.width, height: box.height });
    };
    measure();
    window.addEventListener('resize', measure);
    // Fonts and late layout may still move things.
    const timer = setInterval(measure, 300);
    return () => {
      window.removeEventListener('resize', measure);
      clearInterval(timer);
    };
  }, [step?.id]);

  useEffect(() => {
    if (!touring) return;
    const onKey = (event: KeyboardEvent) => {
      if (event.key === 'Escape') finish();
      else if (event.key === 'Enter' || event.key === 'ArrowRight' || event.key === ' ') index + 1 < steps.length ? setIndex(index + 1) : finish();
      else if (event.key === 'ArrowLeft') setIndex(Math.max(0, index - 1));
      else if (event.key !== 'Tab') return;
      event.preventDefault();
      event.stopPropagation();
    };
    window.addEventListener('keydown', onKey, true);
    return () => window.removeEventListener('keydown', onKey, true);
  }, [touring, index, steps.length, finish]);

  if (!touring || !step || !place) return null;
  const pad = 6;
  const hole = { left: place.x - pad, top: place.y - pad, width: place.width + pad * 2, height: place.height + pad * 2 };
  // The pointer's tip rests on the target: inside a small one, near the start of a wide one.
  const tip = { x: place.x + Math.min(place.width * 0.6, 150), y: place.y + Math.min(place.height * 0.62, 46) };
  const left = Math.min(Math.max(16, tip.x - 40), window.innerWidth - CARD - 16);
  const vertical = step.side === 'below' ? { top: hole.top + hole.height + GAP } : { bottom: window.innerHeight - hole.top + GAP };
  const final = index + 1 === steps.length;
  return (
    <div className="fixed inset-0 z-[70]" role="dialog" aria-modal="true" aria-label={t(`tour.${step.id}.title`)} data-testid="tour" data-step={step.id}>
      <div className="tour-hole" style={hole} />
      <svg className="tour-pointer" width="26" height="30" viewBox="0 0 26 30" style={{ left: tip.x, top: tip.y }} aria-hidden>
        <path d="M3 2.5 L3 22.2 L8.3 17.6 L11.9 26 L16 24.2 L12.4 16 L19.6 15.4 Z" fill="var(--fg)" stroke="var(--bg)" strokeWidth="2" strokeLinejoin="round" />
      </svg>
      <div key={step.id} className="tour-card fade-in fixed rounded-2xl border border-line bg-elevated px-4 pt-3.5 pb-3 shadow-card" style={{ left, width: CARD, ...vertical }}>
        <span
          className="tour-arrow"
          data-side={step.side}
          style={{ left: Math.min(Math.max(22, tip.x - left), CARD - 22) }}
        />
        <div className="text-[14px] font-semibold">{t(`tour.${step.id}.title`)}</div>
        <p className="mt-1 text-[13px] leading-[1.6] text-muted">{t(`tour.${step.id}.body`)}</p>
        <div className="mt-3 flex items-center gap-1">
          <span className="flex flex-1 items-center gap-1.5" aria-hidden>
            {steps.map((item, position) => (
              <span key={item.id} className={`h-1.5 rounded-full transition-all ${position === index ? 'w-4 bg-accent' : 'w-1.5 bg-line-strong'}`} />
            ))}
          </span>
          {!final && (
            <button type="button" onClick={finish} data-testid="tour-skip" className="rounded-lg px-2.5 py-1 text-[12.5px] text-muted hover:bg-hover hover:text-fg">
              {t('tour.skip')}
            </button>
          )}
          <button
            type="button"
            autoFocus
            data-testid="tour-next"
            onClick={() => (final ? finish() : setIndex(index + 1))}
            className="rounded-lg bg-accent px-3 py-1 text-[12.5px] font-medium text-accent-fg hover:opacity-90"
          >
            {t(final ? 'tour.done' : 'tour.next')}
          </button>
        </div>
      </div>
    </div>
  );
}

/** Starts the guide once, on the first start screen with a model configured. */
export function useFirstTour(ready: boolean): void {
  const seen = useStore((state) => state.settings?.tourSeen ?? true);
  useEffect(() => {
    if (!ready || seen) return;
    const timer = setTimeout(() => useUi.setState({ touring: true, table: null }), 700);
    return () => clearTimeout(timer);
  }, [ready, seen]);
}
