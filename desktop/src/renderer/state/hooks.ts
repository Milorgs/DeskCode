import { useCallback } from 'react';
import { translate, type Translate } from '../i18n';
import { useStore } from './store';

export function useT(): Translate {
  const lang = useStore((state) => state.lang);
  return useCallback<Translate>((key, vars) => translate(lang, key, vars), [lang]);
}
