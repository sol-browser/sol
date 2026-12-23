import type { TreeNode } from '../../../packages/browser-contracts/src';
import { bundledSiteId, displayedAddress } from './site-icon-model';
import gmail from './site-icons/gmail.png?inline';
import drive from './site-icons/drive.png?inline';
import calendar from './site-icons/calendar.png?inline';
import youtube from './site-icons/youtube.png?inline';
import github from './site-icons/github.png?inline';
import reddit from './site-icons/reddit.png?inline';
import chatgpt from './site-icons/chatgpt.webp?inline';
import notion from './site-icons/notion.ico?inline';
import spotify from './site-icons/spotify.ico?inline';
import sol from './site-icons/sol.ico?inline';

// Inline even the larger ICO files. The trusted UI never contacts a site for these.
export const siteIcons = new Map(Object.entries({
  gmail, drive, calendar, youtube, github, reddit, chatgpt, notion, spotify, sol,
}));

export function siteFavicon(node: Pick<TreeNode, 'url' | 'currentUrl' | 'live' | 'favicon'>) {
  if (node.favicon) return node.favicon;
  const id = bundledSiteId(displayedAddress(node));
  return id && siteIcons.get(id);
}
