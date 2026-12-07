import { useState } from 'react';
import type { Command } from './bridge';
import { Icon } from './Icon';
import { useMessages } from './i18n';

type Props = {
  back?: boolean;
  forward?: boolean;
  loading?: boolean;
  reloadEnabled?: boolean;
  command: (command: Command) => void;
};

export function NavigationButtons({ back, forward, loading, reloadEnabled, command }: Props) {
  const t = useMessages();
  const [spinning, setSpinning] = useState(false);
  // Middle-click opens the adjacent history entry in a tab. Right-click shows history.
  const stop = loading && !spinning;
  return <>
    {([['back', -1, back], ['forward', 1, forward]] as const).map(([direction, offset, enabled]) =>
      <button key={direction} className="icon-button" type="button" data-nav={direction} disabled={!enabled}
        aria-label={t(direction === 'back' ? 'toolbar.back' : 'toolbar.forward')}
        onClick={() => command({ method: direction === 'back' ? 'navigation.back' : 'navigation.forward' })}
        onMouseDown={event => { if (event.button === 1) event.preventDefault(); }}
        onAuxClick={event => {
          if (event.button !== 1) return;
          event.preventDefault();
          command({ method: 'navigation.openEntry', offset });
        }}
        onContextMenu={event => {
          event.preventDefault();
          event.stopPropagation();
          const bounds = event.currentTarget.getBoundingClientRect();
          command({ method: 'navigation.historyMenu', x: Math.max(0, Math.round(bounds.x)),
            y: Math.max(0, Math.round(bounds.y)), width: Math.max(1, Math.round(bounds.width)),
            height: Math.max(1, Math.round(bounds.height)) });
        }}>
        <Icon name={direction} />
      </button>)}
    <button className="icon-button" type="button" data-nav={stop ? 'stop' : 'reload'} disabled={!reloadEnabled}
      aria-label={t(loading ? 'toolbar.stop' : 'toolbar.reload')}
      onClick={event => {
        if (!loading) {
          setSpinning(true);
          spin(event.currentTarget, () => setSpinning(false));
        }
        command({ method: loading ? 'navigation.stop' : 'navigation.reload' });
      }}>
      <Icon name={stop ? 'close' : 'reload'} />
    </button>
  </>;
}

// Toolbar motion: pressed, the arrows lean their way and Reload turns a little
// (style.css, :active); a Reload click then completes the turn from there.
const reducedMotion = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
function spin(button: HTMLElement, done: () => void) {
  const icon = button.querySelector('.icon');
  if (reducedMotion() || !icon) { done(); return; }
  icon.animate([{ transform: 'rotate(35deg)' }, { transform: 'rotate(360deg)' }], { duration: 520, easing: 'cubic-bezier(.25,.8,.3,1)' }).finished.then(done, done);
}
