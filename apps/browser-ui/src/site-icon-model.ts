import type { TreeNode } from '../../../packages/browser-contracts/src';

const origins = new Map<string, string>([
  ['https://mail.google.com', 'gmail'],
  ['https://www.youtube.com', 'youtube'],
  ['https://drive.google.com', 'drive'],
  ['https://calendar.google.com', 'calendar'],
  ['https://chatgpt.com', 'chatgpt'],
  ['https://github.com', 'github'],
  ['https://www.notion.so', 'notion'],
  ['https://www.reddit.com', 'reddit'],
  ['https://open.spotify.com', 'spotify'],
  ['https://sol-browser.app', 'sol'],
]);

export function displayedAddress(node: Pick<TreeNode, 'url' | 'currentUrl' | 'live'>) {
  return node.live && node.currentUrl && node.currentUrl !== 'about:blank' ? node.currentUrl : node.url;
}

export function bundledSiteId(address: string) {
  if (!address.startsWith('https://')) return undefined;
  try {
    const url = new URL(address);
    if (!url.username && !url.password) return origins.get(url.origin);
  } catch { /* Incomplete addresses use the generic icon. */ }
}
