import { useSyncExternalStore } from 'react';

function subscribe(listener: () => void): () => void {
  window.addEventListener('resize', listener);
  return () => window.removeEventListener('resize', listener);
}

/** The window's width in CSS pixels. */
export function useWindowWidth(): number {
  return useSyncExternalStore(subscribe, () => window.innerWidth);
}

/** Below this the sidebar opens over the conversation instead of beside it. */
export const NARROW = 860;
export const SIDEBAR = 256;
/** What the conversation keeps beside the drawer; with less, the drawer lies over it. */
export const CONVERSATION = 480;
