// Settings search: beginnings of words, any case and accents, English and Ukrainian at once,
// and one slip (a wrong, missing, extra or swapped letter) in words of five letters or more.
export type SearchField = { text: string; weight: number };
export type SearchItem = { id: string; fields: SearchField[] };

export const foldText = (text: string) => text.toLowerCase().normalize('NFD').replace(/\p{M}|['’ʼ]/gu, '');
export const searchWords = (text: string) => foldText(text).match(/[\p{L}\p{N}]+/gu) ?? [];

function oneSlip(a: string, b: string) {
  let same = 0;
  while (same < a.length && a[same] === b[same]) same += 1;
  const x = a.slice(same), y = b.slice(same);
  return x.slice(1) === y.slice(1) || x === y.slice(1) || x.slice(1) === y ||
    (x.length > 1 && x[0] === y[1] && x[1] === y[0] && x.slice(2) === y.slice(2));
}
function wordScore(query: string, word: string) {
  if (word === query) return 1.2;
  if (word.startsWith(query)) return 1;
  // The slip may change the length, so the beginning compared is one longer or shorter too.
  return query.length >= 5 && [-1, 0, 1].some(extra => oneSlip(query, word.slice(0, query.length + extra))) ? .4 : 0;
}

/** Items that have every word of |query|, best first (the given order between equals). */
export function searchSettings(items: readonly SearchItem[], query: string): string[] {
  const parts = searchWords(query);
  if (!parts.length) return [];
  return items.map(item => {
    let total = 0;
    for (const part of parts) {
      const best = Math.max(0, ...item.fields.flatMap(({ text, weight }) => searchWords(text).map(word => wordScore(part, word) * weight)));
      if (!best) return { id: item.id, total: 0 };
      total += best;
    }
    return { id: item.id, total };
  }).filter(item => item.total > 0).sort((a, b) => b.total - a.total).map(item => item.id);
}

/** |text| cut into pieces, with the beginnings of words that |query| typed marked. */
export function markMatches(text: string, query: string): { text: string; match: boolean }[] {
  const parts = searchWords(query).sort((a, b) => b.length - a.length);
  if (!parts.length) return [{ text, match: false }];
  const pieces: { text: string; match: boolean }[] = [];
  for (const piece of text.split(/([\p{L}\p{N}\p{M}'’ʼ]+)/u)) {
    if (!piece) continue;
    const part = parts.find(candidate => foldText(piece).startsWith(candidate));
    let end = 0;
    if (part) while (end < piece.length && foldText(piece.slice(0, end)).length < part.length) end += 1;
    if (end) pieces.push({ text: piece.slice(0, end), match: true });
    if (end < piece.length) pieces.push({ text: piece.slice(end), match: false });
  }
  return pieces;
}
