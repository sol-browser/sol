import type { LinkRoute } from '../../../packages/browser-contracts/src/index.ts';

export const linkRoutePlaceholders: Record<LinkRoute['match'], string> = {
  contains: 'example.com/team/', exact: 'https://example.com/page', regex: String.raw`example\.com/team/\d+$`,
};

/** Leading and trailing spaces only, as native validation trims them; a loop, not a
 * regular expression (SonarCloud S8786: `/^ +| +$/` backtracks on long runs of spaces). */
export function trimSpaces(value: string) {
  let start = 0, end = value.length;
  while (start < end && value[start] === ' ') start += 1;
  while (end > start && value[end - 1] === ' ') end -= 1;
  return value.slice(start, end);
}
