// Library → Boosts (after Zen's Library section): every Boost of the profile, from native
// (windows/boost_library.cpp), which checks every command again.
export type LibraryBoost = { host: string; id: string; name: string; active: boolean; zaps: number; focus: number;
  css: boolean; color: boolean; font: boolean };

const object = (value: unknown): value is Record<string, unknown> => typeof value === 'object' && value !== null && !Array.isArray(value);
const count = (value: unknown) => Number.isInteger(value) && (value as number) >= 0 && (value as number) <= 100;

export function parseLibraryBoosts(value: unknown): LibraryBoost[] {
  if (!object(value) || !Array.isArray(value.boosts) || value.boosts.length > 200) throw new Error('Invalid Boosts');
  return value.boosts.map(item => {
    if (!object(item) || typeof item.host !== 'string' || !/^[a-z0-9.-]{1,253}$/.test(item.host) || typeof item.id !== 'string' ||
        !/^[0-9a-f]{16}$/.test(item.id) || typeof item.name !== 'string' || item.name.length > 120 || typeof item.active !== 'boolean' ||
        !count(item.zaps) || !count(item.focus) || typeof item.css !== 'boolean' || typeof item.color !== 'boolean' || typeof item.font !== 'boolean')
      throw new Error('Invalid Boosts');
    return { host: item.host, id: item.id, name: item.name, active: item.active, zaps: item.zaps as number, focus: item.focus as number,
      css: item.css, color: item.color, font: item.font };
  });
}

/** Zen's search: the Boost's name or its site. */
export function filterBoosts(boosts: LibraryBoost[], query: string) {
  const text = query.trim().toLocaleLowerCase();
  return text ? boosts.filter(boost => boost.name.toLocaleLowerCase().includes(text) || boost.host.includes(text)) : boosts;
}

/** What a Boost changes, for its row: colours, text, the number of zapped elements, focus, CSS. */
export function boostParts(boost: LibraryBoost): ({ key: 'color' | 'font' | 'css' | 'focus' } | { key: 'zaps'; count: number })[] {
  return [
    ...(boost.color ? [{ key: 'color' as const }] : []),
    ...(boost.font ? [{ key: 'font' as const }] : []),
    ...(boost.zaps ? [{ key: 'zaps' as const, count: boost.zaps }] : []),
    ...(boost.focus ? [{ key: 'focus' as const }] : []),
    ...(boost.css ? [{ key: 'css' as const }] : []),
  ];
}
