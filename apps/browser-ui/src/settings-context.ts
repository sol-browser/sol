import { createContext, useContext } from 'react';
import type { BrowserPreferences, SettingsCommand, SettingsSnapshot } from '../../../packages/browser-contracts/src';
import type { PageId } from './settings-catalog';

export type SettingsState = {
  data?: SettingsSnapshot;
  /** The preferences with changes that are still being saved. */
  preferences?: BrowserPreferences;
  /** Not loaded yet, or the preferences cannot be changed. */
  disabled: boolean;
  /** One command of a dialog or a list is running. */
  busy: boolean;
  /** Shows and saves one preference; |id| is the setting's (an error appears in its row). */
  set: <K extends keyof BrowserPreferences>(id: string, key: K, value: NonNullable<BrowserPreferences[K]>) => void;
  change: (id: string, command: SettingsCommand, apply: (preferences: BrowserPreferences) => BrowserPreferences) => void;
  /** A command that is not one preference; its error appears at the top of the page. */
  action: (command: SettingsCommand) => Promise<void>;
  refresh: () => void;
  setError: (message: string) => void;
  errors: Record<string, string>;
  open: (page: PageId, setting?: string) => void;
  /** What is typed in the search ("" on a page), the result Enter opens, and the row just jumped to. */
  term: string; picked?: string; flash?: string;
};
export const SettingsContext = createContext<SettingsState | undefined>(undefined);
export function useSettings(): SettingsState {
  const state = useContext(SettingsContext);
  if (!state) throw new Error('No settings around this control');
  return state;
}
