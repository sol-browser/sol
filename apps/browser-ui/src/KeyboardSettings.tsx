import { useState, type KeyboardEvent } from 'react';
import type { KeyboardSetting } from '../../../packages/browser-contracts/src';
import { useMessages } from './i18n';
import { Setting } from './SettingsRows';
import { SettingGroup, SettingRow } from './SettingControls';
import { useSettings } from './settings-context';

/** One command and its keys: click them and press the new combination. */
export function ShortcutRow({ shortcut }: { shortcut: KeyboardSetting }) {
  const t = useMessages();
  const { disabled, change, setError } = useSettings();
  const [recording, setRecording] = useState(false);
  const id = `shortcut.${shortcut.action}`;
  const put = (binding: { key: number; ctrl: boolean; shift: boolean; alt: boolean } | null) =>
    change(id, { method: 'settings.shortcut', action: shortcut.action, binding }, current => current);
  function capture(event: KeyboardEvent<HTMLButtonElement>) {
    if (!recording) return;
    event.preventDefault(); event.stopPropagation();
    if (event.key === 'Escape') { setRecording(false); return; }
    if (['Control', 'Alt', 'Shift', 'Meta'].includes(event.key) || event.repeat) return;
    if (event.metaKey) { setError(t('settings.preference.windowsKeys')); return; }
    const key = event.keyCode;
    if (!key || key > 255) { setError(t('settings.preference.invalidKey')); return; }
    setError(''); setRecording(false);
    put({ key, ctrl: event.ctrlKey, shift: event.shiftKey, alt: event.altKey });
  }
  const none = t('settings.preference.keyboardNone');
  return <SettingRow id={id} title={shortcut.title} reset={shortcut.custom && !disabled ? () => put(null) : undefined}>
    <button type="button" className="settings-shortcut-key" data-recording={recording || undefined} data-none={!shortcut.label || undefined}
      disabled={disabled || !shortcut.editable} aria-label={t('settings.preference.keyboardChange', { action: shortcut.title })}
      title={shortcut.editable ? t('settings.preference.keyboardDefault', { keys: shortcut.defaultLabel || none }) : t('settings.preference.keyboardFixed')}
      onClick={event => { setRecording(true); event.currentTarget.focus(); }} onBlur={() => setRecording(false)} onKeyDown={capture}>
      {recording ? t('settings.preference.keyboardRecord') : shortcut.label || none}</button>
  </SettingRow>;
}

export function KeyboardSettings() {
  const t = useMessages();
  const { data, preferences, disabled, busy, action } = useSettings();
  const keyboard = data?.keyboard ?? [];
  return <>
    <SettingGroup title={t('settings.group.spaces')}><Setting id="spaceShortcutsAlt" /></SettingGroup>
    <SettingGroup title={t('settings.preference.keyboardTitle')}>
      <SettingRow id="shortcuts" title={t('settings.preference.keyboardChangeKeys')} detail={t('settings.preference.keyboardDetail')}>
        <button className="settings-secondary" type="button" disabled={disabled || busy || (!preferences?.littleSolBinding && !keyboard.some(row => row.custom))}
          onClick={() => void action({ method: 'settings.resetShortcuts' })}>{t('settings.preference.keyboardReset')}</button></SettingRow>
      <Setting id="littleSolBinding" />
      {keyboard.map(shortcut => <ShortcutRow key={shortcut.action} shortcut={shortcut} />)}
    </SettingGroup>
  </>;
}
