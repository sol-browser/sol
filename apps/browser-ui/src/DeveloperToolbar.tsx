import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { Camera, CodeXml, Copy, Globe, Image, MousePointerSquareDashed, Terminal, type LucideIcon } from 'lucide-react';
import type { Command, SearchEngine, TreeNode } from '../../../packages/browser-contracts/src';
import { developerLocation } from './development-page';
import { useMessages } from './i18n';
import { resolveNavigationInput } from './navigation-input';
import './developer-toolbar.css';

type Props = { node: TreeNode; disabled: boolean; command: (command: Command) => Promise<unknown>; searchEngine?: SearchEngine };
type Tool = Exclude<Extract<Command, { method: 'developer.action' }>['action'], 'navigate'>;

export function DeveloperToolbar(props: Props) {
  const { node } = props;
  const location = node.developerPage && node.live && !node.crashed && developerLocation(node.currentUrl);
  // A different document must never inherit a previous tab's draft.
  return location ? <Bar key={node.id + location.address} {...props} address={location.address} /> : null;
}

function Bar({ node, address, disabled, command, searchEngine }: Props & { address: string }) {
  const t = useMessages();
  const field = useRef<HTMLInputElement>(null);
  const [draft, setDraft] = useState<string>();
  const [invalid, setInvalid] = useState(false);
  const reset = () => { setDraft(undefined); setInvalid(false); };
  useLayoutEffect(() => {
    const input = field.current;
    // Reset after React restores the committed URL as well as during blur.
    if (input && draft === undefined && document.activeElement !== input) {
      input.setSelectionRange(0, 0);
      input.scrollLeft = 0;
    }
  }, [draft]);
  useEffect(() => {
    // The shell can lose native focus while keeping its active DOM element.
    const release = () => {
      const input = field.current;
      if (input && document.activeElement === input) input.blur();
    };
    window.addEventListener('blur', release);
    return () => window.removeEventListener('blur', release);
  }, []);
  const button = (action: Tool, label: string, Glyph: LucideIcon) =>
    <button type="button" aria-label={label} title={label} data-tool={action} disabled={disabled}
      onClick={() => void command({ method: 'developer.action', id: node.id, action })}>
      <Glyph size={action === 'site' ? 18 : 16} strokeWidth={1.8} aria-hidden="true" />
    </button>;

  return <div className="developer-toolbar" role="toolbar" aria-label={t('site.developer')} data-tab-id={node.id}>
    {button('site', t('toolbar.siteSettings'), CodeXml)}
    <input ref={field} aria-label={t('toolbar.address')} dir="ltr" type="text" spellCheck={false} autoComplete="off"
      readOnly={draft === undefined} value={draft ?? address} disabled={disabled} maxLength={4096}
      aria-invalid={invalid} title={invalid ? t('developer.invalid') : address}
      onClick={({ currentTarget: input }) => {
        if (draft === undefined && input.selectionStart === input.selectionEnd) { setDraft(address); input.select(); }
      }}
      onChange={event => { setDraft(event.target.value); setInvalid(false); }}
      onBlur={event => {
        const input = event.currentTarget;
        input.setSelectionRange(0, 0);
        input.scrollLeft = 0;
        reset();
      }}
      onKeyDown={event => {
        const input = event.currentTarget;
        if (event.nativeEvent.isComposing) return;
        if (event.key === 'Escape') { event.preventDefault(); input.blur(); return; }
        if (draft === undefined) {
          if (event.key === 'Enter') { event.preventDefault(); setDraft(address); input.select(); }
          else if (event.key.length === 1 && !event.ctrlKey && !event.altKey && !event.metaKey) {
            event.preventDefault(); setDraft(event.key);
          }
          return;
        }
        if (event.key !== 'Enter') return;
        event.preventDefault();
        try {
          const { url } = resolveNavigationInput(draft, searchEngine);
          if (!developerLocation(url)) { setInvalid(true); return; }
          input.blur();
          void command({ method: 'developer.action', id: node.id, action: 'navigate', url });
        } catch { setInvalid(true); }
      }} />
    {button('copy', t('toolbar.copy'), Copy)}
    <span className="developer-shots">
      {button('portrait', t('developer.portrait'), Image)}
      {button('capture', t('developer.capture'), Camera)}
    </span>
    <span className="developer-tools">
      {button('console', t('native.menu.DevConsole'), Terminal)}
      {button('network', t('native.menu.DevNetwork'), Globe)}
      {button('inspect', t('native.menu.DevInspect'), MousePointerSquareDashed)}
    </span>
  </div>;
}
