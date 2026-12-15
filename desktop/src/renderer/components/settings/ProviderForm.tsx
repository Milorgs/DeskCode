import { ChevronRight, KeyRound, List, LoaderCircle } from 'lucide-react';
import { useEffect, useMemo, useState, type ReactNode } from 'react';
import type { ModelInfo, Provider, ProviderInput } from '../../../shared/protocol';
import type { MessageKey } from '../../i18n';
import { formatWindow, parseWindow, suggestName } from '../../lib/models';
import { useT } from '../../state/hooks';
import { errorText, loadPresets, saveProvider, useStore } from '../../state/store';

const inputClass =
  'w-full rounded-lg border border-line bg-bg px-2.5 py-1.5 text-[13px] outline-none placeholder:text-faint focus:border-accent disabled:opacity-60';
const EFFORTS = ['none', 'minimal', 'low', 'medium', 'high', 'xhigh', 'max'];

function Field({ label, children, hint }: { label: string; children: ReactNode; hint?: ReactNode }) {
  return (
    <label className="block">
      <span className="mb-1 block text-xs font-medium text-muted">{label}</span>
      {children}
      {hint && <span className="mt-1 block text-xs text-faint">{hint}</span>}
    </label>
  );
}

/**
 * Adds a model configuration, or changes one. Keys go to serve and are never
 * shown again; leaving the key empty while editing keeps the saved one.
 */
export function ProviderForm({
  editing,
  makeActive,
  submitLabel,
  onSaved,
  onCancel,
}: {
  editing?: Provider | null;
  makeActive?: boolean;
  submitLabel?: string;
  onSaved: (provider: Provider) => void;
  onCancel?: () => void;
}) {
  const t = useT();
  const presets = useStore((state) => state.presets);
  // Selected as is and derived here: a selector returning a new array would re-render forever.
  const saved = useStore((state) => state.providers?.providers);
  const taken = useMemo(() => saved?.map((provider) => provider.name) ?? [], [saved]);
  const [presetId, setPresetId] = useState('');
  const [name, setName] = useState(editing?.name ?? '');
  const [nameTouched, setNameTouched] = useState(!!editing);
  const [protocol, setProtocol] = useState<'openai' | 'anthropic'>(editing?.protocol === 'anthropic' ? 'anthropic' : 'openai');
  const [baseUrl, setBaseUrl] = useState(editing?.base_url ?? '');
  const [apiKey, setApiKey] = useState('');
  const [model, setModel] = useState(editing?.model ?? '');
  const [reported, setReported] = useState<number | undefined>(undefined);
  const [effort, setEffort] = useState(editing?.reasoning_effort ?? '');
  const initialWindow = editing?.context_window_setting ? formatWindow(editing.context_window_setting) : '';
  const [windowText, setWindowText] = useState(initialWindow);
  const [advanced, setAdvanced] = useState(!!(editing?.reasoning_effort || editing?.context_window_setting));
  const [models, setModels] = useState<ModelInfo[] | null>(null);
  const [listing, setListing] = useState(false);
  const [listError, setListError] = useState('');
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');

  useEffect(() => {
    void loadPresets();
  }, []);

  const preset = presets?.find((item) => item.id === presetId);

  // A new configuration starts from the first preset once the list arrives.
  useEffect(() => {
    if (editing || presetId || !presets?.length) return;
    choosePreset(presets[0].id);
  }, [presets]);

  function choosePreset(id: string) {
    const next = presets?.find((item) => item.id === id);
    setPresetId(id);
    if (!next) return;
    setProtocol(next.protocol);
    setBaseUrl(next.base_url);
    setModel(next.model);
    setReported(undefined);
    setModels(null);
    setListError('');
    if (!nameTouched) setName(suggestName(next.id, taken));
  }

  // The app's own wording when it knows the preset, else serve's label.
  const presetLabel = (id: string, fallback: string) => {
    const key = `preset.${id}` as MessageKey;
    const text = t(key);
    return text === key ? fallback : text;
  };

  const keyPlaceholder = editing?.has_key ? t('form.keySaved') : preset && !preset.needs_key ? t('form.keyOptional') : 'sk-…';

  async function fetchModels() {
    setListing(true);
    setListError('');
    const result = await window.desk.listModels({
      protocol,
      base_url: baseUrl.trim(),
      ...(apiKey.trim() ? { api_key: apiKey } : {}),
      ...(editing ? { profile: editing.name } : {}),
      ...(presetId ? { preset: presetId } : {}),
    });
    setListing(false);
    if (!result.ok) {
      setModels(null);
      setListError(errorText(result));
      return;
    }
    setModels(result.data.models);
    if (result.data.models.length === 0) setListError(t('form.noModels'));
  }

  const shownModels = useMemo(() => {
    if (!models) return [];
    const query = model.trim().toLowerCase();
    const exact = models.some((item) => item.id.toLowerCase() === query);
    return exact || !query ? models : models.filter((item) => item.id.toLowerCase().includes(query));
  }, [models, model]);

  async function submit() {
    setError('');
    if (!name.trim() || !baseUrl.trim() || !model.trim()) {
      setError(t('form.required'));
      return;
    }
    const windowValue = parseWindow(windowText);
    if (windowValue === undefined) {
      setError(t('form.windowInvalid'));
      return;
    }
    if (!editing && preset?.needs_key && !apiKey.trim()) {
      setError(t('form.keyRequired'));
      return;
    }
    const input: ProviderInput = {
      profile: name.trim(),
      protocol,
      base_url: baseUrl.trim(),
      model: model.trim(),
      ...(editing ? { original: editing.name } : presetId ? { preset: presetId } : {}),
      ...(apiKey.trim() ? { api_key: apiKey } : {}),
      ...(effort !== (editing?.reasoning_effort ?? '') ? { reasoning_effort: effort } : {}),
      ...(windowText !== initialWindow ? { context_window: windowValue ?? 0 } : {}),
      ...(reported ? { reported_context_window: reported } : {}),
      ...(makeActive ? { make_active: true } : {}),
    };
    setSaving(true);
    const result = await saveProvider(input);
    setSaving(false);
    if (!result.ok) {
      setError(result.error);
      return;
    }
    setApiKey('');
    onSaved(result.provider);
  }

  return (
    <form
      className="space-y-3"
      data-testid="provider-form"
      onSubmit={(event) => {
        event.preventDefault();
        void submit();
      }}
    >
      {!editing && (
        <Field label={t('form.provider')}>
          <select value={presetId} onChange={(event) => choosePreset(event.target.value)} className={inputClass} data-testid="form-preset">
            {(presets ?? []).map((item) => (
              <option key={item.id} value={item.id}>
                {presetLabel(item.id, item.label)}
              </option>
            ))}
          </select>
        </Field>
      )}
      <div className="grid grid-cols-2 gap-3">
        <Field label={t('form.name')}>
          <input
            value={name}
            maxLength={40}
            spellCheck={false}
            onChange={(event) => {
              setName(event.target.value);
              setNameTouched(true);
            }}
            className={inputClass}
            data-testid="form-name"
          />
        </Field>
        <Field label={t('form.protocol')}>
          <select value={protocol} onChange={(event) => setProtocol(event.target.value as 'openai' | 'anthropic')} className={inputClass} data-testid="form-protocol">
            <option value="openai">{t('form.protocol.openai')}</option>
            <option value="anthropic">{t('form.protocol.anthropic')}</option>
          </select>
        </Field>
      </div>
      <Field label={t('form.baseUrl')}>
        <input value={baseUrl} spellCheck={false} onChange={(event) => setBaseUrl(event.target.value)} className={inputClass} data-testid="form-base-url" />
      </Field>
      <Field label={t('form.apiKey')} hint={t('form.keyHint')}>
        <div className="relative">
          <KeyRound size={14} className="pointer-events-none absolute top-1/2 left-2.5 -translate-y-1/2 text-faint" />
          <input
            type="password"
            value={apiKey}
            autoComplete="off"
            spellCheck={false}
            placeholder={keyPlaceholder}
            onChange={(event) => setApiKey(event.target.value)}
            className={`${inputClass} pl-8`}
            data-testid="form-api-key"
          />
        </div>
      </Field>
      <Field label={t('form.model')}>
        <div className="flex gap-2">
          <input
            value={model}
            spellCheck={false}
            placeholder={t('form.modelPlaceholder')}
            onChange={(event) => {
              setModel(event.target.value);
              setReported(undefined);
            }}
            className={inputClass}
            data-testid="form-model"
          />
          <button
            type="button"
            onClick={() => void fetchModels()}
            disabled={listing || !baseUrl.trim()}
            className="inline-flex shrink-0 items-center gap-1.5 rounded-lg border border-line px-2.5 text-[12.5px] hover:bg-hover disabled:opacity-50"
            data-testid="form-fetch-models"
          >
            {listing ? <LoaderCircle size={13} className="animate-spin" /> : <List size={13} />}
            {t('form.fetchModels')}
          </button>
        </div>
      </Field>
      {listError && <div className="selectable text-xs text-danger">{listError}</div>}
      {models && models.length > 0 && (
        <div className="rounded-lg border border-line" data-testid="form-models">
          <div className="border-b border-line px-2.5 py-1 text-[11px] text-faint">{t('form.modelsCount', { count: models.length })}</div>
          <div className="max-h-36 overflow-y-auto p-1">
            {shownModels.length === 0 && <div className="px-2 py-1 text-xs text-muted">{t('form.noModels')}</div>}
            {shownModels.slice(0, 300).map((item) => (
              <button
                key={item.id}
                type="button"
                data-testid="form-model-option"
                onClick={() => {
                  setModel(item.id);
                  setReported(item.reported_context_window);
                }}
                className={`flex w-full items-center justify-between gap-2 rounded-md px-2 py-1 text-left font-mono text-[12px] hover:bg-hover ${
                  item.id === model ? 'bg-subtle' : ''
                }`}
              >
                <span className="truncate">{item.id}</span>
                {item.reported_context_window ? <span className="shrink-0 text-[11px] text-faint">{formatWindow(item.reported_context_window)}</span> : null}
              </button>
            ))}
          </div>
        </div>
      )}
      <div>
        <button type="button" onClick={() => setAdvanced(!advanced)} className="flex items-center gap-1 text-xs text-muted hover:text-fg">
          <ChevronRight size={13} className={`transition-transform ${advanced ? 'rotate-90' : ''}`} />
          {t('form.advanced')}
        </button>
        {advanced && (
          <div className="mt-2 grid grid-cols-2 gap-3">
            <Field label={t('form.effort')}>
              <select value={effort} onChange={(event) => setEffort(event.target.value)} className={inputClass}>
                <option value="">{t('form.effortDefault')}</option>
                {EFFORTS.filter((item) => item !== 'minimal' || protocol === 'openai').map((item) => (
                  <option key={item} value={item}>
                    {item}
                  </option>
                ))}
              </select>
            </Field>
            <Field label={t('form.window')}>
              <input value={windowText} placeholder={t('form.windowPlaceholder')} onChange={(event) => setWindowText(event.target.value)} className={inputClass} />
            </Field>
          </div>
        )}
      </div>
      {error && (
        <div className="selectable rounded-lg bg-danger-soft px-3 py-2 text-[12.5px] text-danger" data-testid="form-error">
          {error}
        </div>
      )}
      <div className="flex justify-end gap-2 pt-1">
        {onCancel && (
          <button type="button" onClick={onCancel} className="rounded-lg px-3 py-1.5 text-[13px] text-muted hover:bg-hover">
            {t('common.cancel')}
          </button>
        )}
        <button
          type="submit"
          disabled={saving}
          className="inline-flex items-center gap-1.5 rounded-lg bg-accent px-3.5 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90 disabled:opacity-60"
          data-testid="form-save"
        >
          {saving && <LoaderCircle size={13} className="animate-spin" />}
          {submitLabel ?? t('form.save')}
        </button>
      </div>
    </form>
  );
}
