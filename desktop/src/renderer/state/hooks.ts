import { useCallback, useMemo } from 'react';
import type { SessionMember } from '../../shared/protocol';
import { translate, type Translate } from '../i18n';
import { draftMembers, seatsOf, type Seat } from '../lib/seats';
import { activeView, mainProfile, useStore } from './store';
import { useUi } from './ui';

export function useT(): Translate {
  const lang = useStore((state) => state.lang);
  return useCallback<Translate>((key, vars) => translate(lang, key, vars), [lang]);
}

const NOBODY: never[] = [];

/** Who is in the conversation on screen, whether it has started or not. */
export function useMembers(): SessionMember[] {
  const members = useStore((state) => activeView(state)?.summary.members ?? NOBODY);
  const chosen = useStore((state) => (state.active ? NOBODY : (state.draft?.members ?? NOBODY)));
  return useMemo(() => (chosen.length > 0 ? draftMembers(chosen) : members), [members, chosen]);
}

/** The same people as they sit in the discussion about to start. */
export function useSeats(): Seat[] {
  const members = useMembers();
  const main = useStore(mainProfile);
  const out = useUi((state) => state.table?.out ?? NOBODY);
  return useMemo(() => seatsOf(members, main, out), [members, main, out]);
}
