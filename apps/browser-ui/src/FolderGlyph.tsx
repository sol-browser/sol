import type { SVGProps } from 'react';
import { FOLDER_ICON_PATHS } from './folder-icon-paths';

/** A folder's filled glyph (Fluent UI System Icons, docs/folder-icons.md). "small" is the
 *  16 px drawing, used on the folder itself; "large" the 20 px one, used in the picker. */
// A GitHub Live Folder's glyph (docs/live-folders.md): the GitHub mark from GitHub's Octicons
// (mark-github-16, MIT; ui/licenses/octicons.txt), as GitHub allows for an integration with GitHub.
const GITHUB_MARK = 'M6.766 11.328c-2.063-.25-3.516-1.734-3.516-3.656 0-.781.281-1.625.75-2.188-.203-.515-.172-1.609.063-2.062.625-.078 1.468' +
  '.25 1.968.703.594-.187 1.219-.281 1.985-.281.765 0 1.39.094 1.953.265.484-.437 1.344-.765 1.969-.687.218.422.25 1.515.04' +
  '6 2.047.5.593.766 1.39.766 2.203 0 1.922-1.453 3.375-3.547 3.64.531.344.89 1.094.89 1.954v1.625c0 .468.391.734.86.547C13' +
  '.781 14.359 16 11.53 16 8.03 16 3.61 12.406 0 7.984 0 3.563 0 0 3.61 0 8.031a7.88 7.88 0 0 0 5.172 7.422c.422.156.828-.1' +
  '25.828-.547v-1.25c-.219.094-.5.156-.75.156-1.031 0-1.64-.562-2.078-1.609-.172-.422-.36-.672-.719-.719-.187-.015-.25-.093' +
  '-.25-.187 0-.188.313-.328.625-.328.453 0 .844.281 1.25.86.313.452.64.655 1.031.655s.641-.14 1-.5c.266-.265.47-.5.657-.65' +
  '6';
export function FolderGlyph({ id, size, variant = 'large', ...rest }: { id: string; size: number; variant?: 'small' | 'large' } & SVGProps<SVGSVGElement>) {
  if (id === 'live-github') {
    return <svg width={size} height={size} viewBox="-1 -1 18 18" fill="currentColor" stroke="none" aria-hidden="true" focusable="false" {...rest}>
      <path d={GITHUB_MARK} />
    </svg>;
  }
  const glyph = FOLDER_ICON_PATHS[id];
  if (!glyph) return null;
  const [box, paths] = glyph[variant];
  return <svg width={size} height={size} viewBox={`0 0 ${box} ${box}`} fill="currentColor" stroke="none" aria-hidden="true" focusable="false" {...rest}>
    {paths.map((d, index) => <path key={index} d={d} />)}
  </svg>;
}
/** Whether this build can draw |id| (an id from a newer build shows a plain folder). */
export const hasFolderGlyph = (id: string | undefined): id is string => !!id && (id === 'live-github' || Object.hasOwn(FOLDER_ICON_PATHS, id));
