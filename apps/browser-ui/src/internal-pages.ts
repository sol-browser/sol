import type { MessageId, Translate } from './i18n.ts';

// Sol's own pages live at sol://ui/<name>.html (the trusted UI origin), but
// people see and type short addresses, like chrome://history in Chrome.
// Native maps a submitted short address back (trust_policy.h).
const PAGES = [
  { url: 'sol://ui/history.html', address: 'sol://history', title: 'History', titleId: 'history.title' },
  { url: 'sol://ui/downloads.html', address: 'sol://downloads', title: 'Downloads', titleId: 'settings.section.downloads' },
  { url: 'sol://ui/easels.html', address: 'sol://easels', title: 'Easels', titleId: 'easel.list.title' },
] as const;
export type InternalPage = { url: string; address: string; title: string; titleId: MessageId };
// One address per Easel board (trust_policy.h, EaselIdFromUrl); its page names the tab.
const EASEL = /^sol:\/\/ui\/easel\/[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\.html$/;
export const isEaselUrl = (url: string) => EASEL.test(url) || url === PAGES[2].url;

export const internalPageTitle = (page: InternalPage, translate?: Translate) => translate?.(page.titleId) ?? page.title;

function withoutTrailingSlashes(text: string): string {
  let end = text.length;
  while (end > 0 && text.charCodeAt(end - 1) === 47) --end;  // "/"
  return text.slice(0, end);
}

/** The page for its real URL or its short address (typed: any case, trailing slash). */
export function internalPage(value: string): InternalPage | undefined {
  if (EASEL.test(value)) return { url: value, address: value, title: 'Easel', titleId: 'easel.title' };
  const typed = withoutTrailingSlashes(value.trim().toLowerCase());
  return PAGES.find(page => page.url === value || page.address === typed);
}
/** What the address bar shows: the short address for Sol's pages, else the URL. */
export const shownAddress = (url: string) => internalPage(url)?.address ?? url;
