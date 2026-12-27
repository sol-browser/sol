// Generated scene images, shared by every UI window and kept across restarts
// in the sol://ui origin's IndexedDB. Drawing and encoding a scene costs a few
// hundred milliseconds; reading it back costs a few. Entries are keyed by the
// art version, so changed generators never reuse old pictures.
export const ART_VERSION = 2;
const DATABASE = 'sol.theme.art', STORE = 'art', LIMIT = 24;

type Entry = { blob: Blob; time: number };

function open(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open(DATABASE, 1);
    request.onupgradeneeded = () => request.result.createObjectStore(STORE);
    request.onsuccess = () => resolve(request.result);
    request.onerror = () => reject(request.error ?? new Error('Texture cache did not open'));
  });
}

function transaction<T>(mode: IDBTransactionMode, work: (store: IDBObjectStore) => IDBRequest<T> | void): Promise<T | undefined> {
  return open().then(db => new Promise<T | undefined>((resolve, reject) => {
    const tx = db.transaction(STORE, mode);
    const request = work(tx.objectStore(STORE));
    tx.oncomplete = () => { db.close(); resolve(request ? request.result : undefined); };
    tx.onabort = tx.onerror = () => { db.close(); reject(tx.error ?? new Error('Texture cache transaction failed')); };
  }));
}

export async function cachedArt(key: string): Promise<Blob | undefined> {
  try {
    const entry = await transaction<Entry>('readonly', store => store.get(`${ART_VERSION}:${key}`));
    return entry?.blob instanceof Blob ? entry.blob : undefined;
  } catch { return undefined; }
}

/** Stores |blob| and drops the oldest entries beyond the limit. Failures only cost a redraw later. */
export async function storeArt(key: string, blob: Blob) {
  try {
    await transaction('readwrite', store => { store.put({ blob, time: Date.now() } satisfies Entry, `${ART_VERSION}:${key}`); });
    await transaction('readwrite', store => {
      const request = store.openCursor();
      const entries: { key: IDBValidKey; time: number }[] = [];
      request.onsuccess = () => {
        const cursor = request.result;
        if (cursor) {
          const value = cursor.value as Entry;
          // Pictures of an older art version are never read again.
          if (!String(cursor.key).startsWith(`${ART_VERSION}:`)) cursor.delete();
          else entries.push({ key: cursor.key, time: value.time });
          cursor.continue();
          return;
        }
        entries.sort((a, b) => b.time - a.time);
        for (const old of entries.slice(LIMIT)) store.delete(old.key);
      };
    });
  } catch { /* Storage unavailable or full: the scene is drawn again next time. */ }
}
