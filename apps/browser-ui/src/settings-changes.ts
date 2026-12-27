import type { BrowserPreferences, SettingsCommand, SettingsSnapshot } from '../../../packages/browser-contracts/src/index.ts';

/** One change to the preferences: what is sent, and how the preferences look with it. */
export type SettingChange = { id: string; command: SettingsCommand; apply: (preferences: BrowserPreferences) => BrowserPreferences };
type Events = { saved: (next: SettingsSnapshot, id?: string) => void; failed: (id: string, error: unknown) => void; changed: () => void };

/** Settings show a change at once and save it behind the scenes. Native saves run one at a time
 *  (each starts from the preferences the last one left), and of a setting that keeps moving only
 *  the latest value waits. A change that could not be saved is dropped: the old value is back. */
export class SettingsChanges {
  private readonly waiting = new Map<string, SettingChange>();
  private flying: SettingChange | undefined;
  private last: Promise<unknown> = Promise.resolve();
  private readonly send: (command: SettingsCommand) => Promise<SettingsSnapshot>;
  private readonly events: Events;
  constructor(send: (command: SettingsCommand) => Promise<SettingsSnapshot>, events: Events) { this.send = send; this.events = events; }

  set(change: SettingChange) {
    const queued = this.waiting.has(change.id);
    this.waiting.set(change.id, change);
    this.events.changed();
    if (!queued) void this.enqueue(() => this.save(change.id));
  }
  /** A command that is not one preference (a dialog, a list): takes its turn, and the caller waits for it. */
  async run(command: SettingsCommand) {
    const next = await this.enqueue(() => this.send(command));
    this.events.saved(next);
  }
  /** |preferences| with the changes that are not saved yet. */
  overlay(preferences: BrowserPreferences): BrowserPreferences {
    let next = this.flying ? this.flying.apply(preferences) : preferences;
    for (const change of this.waiting.values()) next = change.apply(next);
    return next;
  }
  private async save(id: string) {
    const change = this.waiting.get(id);
    if (!change) return;
    this.waiting.delete(id);
    this.flying = change;
    try {
      const next = await this.send(change.command);
      this.flying = undefined;
      this.events.saved(next, id);
    } catch (error) {
      this.flying = undefined;
      this.events.failed(id, error);
    }
  }
  private enqueue<T>(task: () => Promise<T>): Promise<T> {
    const result = this.last.then(task);
    this.last = result.catch(() => undefined);
    return result;
  }
}
