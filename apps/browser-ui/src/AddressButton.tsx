import { AddressLoading } from './AddressLoading';
import { useMessages, type Translate } from './i18n';
import { internalPage, internalPageTitle } from './internal-pages';

type Props = { url: string; loading: boolean; disabled: boolean; onOpen: () => void };

export function AddressButton({ url, loading, disabled, onOpen }: Props) {
  const t = useMessages();
  const label = compactAddress(url, t) || t('command.addressStart');
  return <button type="button" className="address address-trigger" aria-label={t('toolbar.address')}
    aria-description={label} disabled={disabled} onClick={onOpen}>
    <AddressLoading loading={loading} />
    <span className="address-text">{label}</span>
  </button>;
}

// The non-editable address button shows the site; editing uses the command bar.
function compactAddress(url: string, t: Translate) {
  const page = internalPage(url); if (page) return internalPageTitle(page, t);
  try {
    const parsed = new URL(url);
    if (parsed.protocol === 'chrome-extension:') return t('toolbar.extensionPage');
    return parsed.hostname.replace(/^www\./, '') || url;
  } catch { return url; }
}
