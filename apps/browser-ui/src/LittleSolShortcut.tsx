import { useEffect, useState } from 'react';
import type { KeyBinding } from '../../../packages/browser-contracts/src';
import { useMessages } from './i18n';
import { SettingRow } from './SettingControls';
import { useSettings } from './settings-context';

const modifiers = [
  [3, 'Ctrl+Alt'], [6, 'Ctrl+Shift'], [5, 'Alt+Shift'], [7, 'Ctrl+Alt+Shift'],
] as const;
const keys = [
  ...Array.from('ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789', label => ({ code: label.charCodeAt(0), label })),
  ...Array.from({ length: 24 }, (_, i) => ({ code: 112 + i, label: `F${i + 1}` })).filter(({ code }) => code !== 123),
];
const defaultBinding: KeyBinding = { key: 78, ctrl: true, alt: true, shift: false };
const modifierMask = (binding: KeyBinding) => Number(binding.ctrl) * 2 + Number(binding.alt) + Number(binding.shift) * 4;
export function littleSolBindingId(binding = defaultBinding) {
  return `${modifierMask(binding)}:${binding.key}`;
}

/** Little Sol's system-wide shortcut: chosen from lists, because the page cannot catch every combination. */
export function LittleSolShortcut() {
  const t = useMessages();
  const { preferences, disabled, change } = useSettings();
  const binding = preferences?.littleSolBinding ?? defaultBinding;
  const saved = littleSolBindingId(binding);
  const [mod, setMod] = useState(modifierMask(binding));
  const [key, setKey] = useState(binding.key);
  const [editing, setEditing] = useState(false);
  // A saved shortcut (from here, a reset or another window) is what the editor starts from.
  useEffect(() => { const [mask, code] = saved.split(':').map(Number); setMod(mask); setKey(code); }, [saved]);
  const title = t('settings.preference.keyboardLittleSol');
  const label = `${modifiers.find(([value]) => value === modifierMask(binding))?.[1]}+${keys.find(item => item.code === binding.key)?.label}`;
  const put = (next: KeyBinding | null) => change('littleSolBinding', { method: 'settings.shortcut', action: 'littleSolGlobal', binding: next }, current => current);
  return <>
    <SettingRow id="littleSolBinding" title={title} detail={t(preferences?.littleSolHotkey === false ? 'settings.preference.keyboardLittleSolDisabled' : 'settings.preference.keyboardGlobal')}
      reset={disabled || saved === littleSolBindingId() ? undefined : () => put(null)}>
      <button type="button" className="settings-shortcut-key" aria-expanded={editing} disabled={disabled}
        aria-label={t('settings.preference.keyboardChange', { action: title })} onClick={() => setEditing(value => !value)}>{label}</button>
    </SettingRow>
    {editing && <form className="settings-shortcut-editor" onSubmit={event => {
      event.preventDefault();
      put({ key, ctrl: (mod & 2) !== 0, alt: (mod & 1) !== 0, shift: (mod & 4) !== 0 });
    }}>
      <label>{t('settings.preference.keyboardModifiers')}
        <select value={mod} disabled={disabled} onChange={event => setMod(Number(event.target.value))}>
          {modifiers.map(([value, name]) => <option key={value} value={value}>{name}</option>)}
        </select>
      </label>
      <label>{t('settings.preference.keyboardKey')}
        <select value={key} disabled={disabled} onChange={event => setKey(Number(event.target.value))}>
          {keys.map(({ code, label: name }) => <option key={code} value={code}>{name}</option>)}
        </select>
      </label>
      <button type="submit" className="settings-secondary" disabled={disabled || `${mod}:${key}` === saved}>{t('common.save')}</button>
    </form>}
  </>;
}
