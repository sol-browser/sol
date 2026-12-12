export type GoogleEditor = 'document' | 'spreadsheets' | 'forms' | 'presentation' | 'drawings';

const editors = new Set<GoogleEditor>(['document', 'spreadsheets', 'forms', 'presentation', 'drawings']);

/** Called only for fallback icons, matching the native favicon cache scopes. */
export function googleEditor(address: string): GoogleEditor | undefined {
  try {
    const url = new URL(address);
    if (url.origin !== 'https://docs.google.com') return undefined;
    const [, first, , managed] = url.pathname.split('/');
    const editor = first === 'a' ? managed : first;
    return editors.has(editor as GoogleEditor) ? editor as GoogleEditor : undefined;
  } catch {
    return undefined;
  }
}
