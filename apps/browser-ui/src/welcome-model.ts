// The setup after the intro (Welcome.tsx), one card per step.
export const WELCOME_STEPS = ['import', 'theme', 'search', 'blocker', 'favorites', 'default'] as const;
export type WelcomeStep = typeof WELCOME_STEPS[number];
/** What an import already brought, so the setup does not ask for it again. */
export type Brought = { theme: boolean; favorites: boolean };
export function welcomeSteps(brought: Brought): WelcomeStep[] {
  return WELCOME_STEPS.filter(step => !(step === 'theme' && brought.theme) && !(step === 'favorites' && brought.favorites));
}
