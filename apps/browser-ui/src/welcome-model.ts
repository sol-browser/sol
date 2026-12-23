// The setup after the intro (Welcome.tsx), one card per step.
export const WELCOME_STEPS = ['import', 'theme', 'search', 'blocker', 'favorites', 'default'] as const;
export type WelcomeStep = typeof WELCOME_STEPS[number];
export function stepCount() { return WELCOME_STEPS.length; }
