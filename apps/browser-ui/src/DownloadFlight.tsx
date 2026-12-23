import { useEffect, useLayoutEffect, useRef, useState, type CSSProperties, type RefObject } from 'react';
import { createPortal } from 'react-dom';
import type { DownloadItem } from '../../../packages/browser-contracts/src';
import { FileIcon } from './FileIcon';
import {
  CATCH_AT, FLIGHT_ICON, FLIGHT_STAGGER_MS, flightDuration, flightKeyframes, flightPath, noteArrivals, randomVariation,
  type Arrival, type ArrivalState, type Box, type FlightPath,
} from './download-flight-model';

// One record per document (the shell and the floating sidebar each have theirs):
// the Downloads button claims new downloads from it, the shared sidebar
// connection keeps it current while no button is shown.
let arrivals: ArrivalState;

/** WorkspaceSidebar (both hosts) keeps the record current, so the first
 * download of a session (the moment the button appears) still flies and a
 * button that mounts later does not replay old ones. A passive effect: the
 * button's layout effect has claimed the same commit's downloads before it. */
export function useDownloadArrivalRecord(started: number, items: DownloadItem[]) {
  useEffect(() => { arrivals = noteArrivals(arrivals, started, items).state; }, [started, items]);
}

type Flight = { key: number; arrival: Arrival; path: FlightPath; delay: number; landing: number };

function shown(element: HTMLElement) {
  if (element.closest('[inert]') || !element.checkVisibility({ opacityProperty: true, visibilityProperty: true })) return false;
  const r = element.getBoundingClientRect();
  return r.width > 0 && r.height > 0 && r.right > 0 && r.bottom > 0 && r.left < innerWidth && r.top < innerHeight;
}
/** Where the page shows: the shell's page slot; in the floating sidebar's own
 * window, the page lies just past its right edge. */
function pageBox(): Box {
  const slot = document.querySelector('.web-slot')?.getBoundingClientRect();
  if (slot && slot.width > 40 && slot.height > 40) return { left: slot.left, top: slot.top, right: slot.right, bottom: slot.bottom };
  return { left: innerWidth, top: 0, right: innerWidth + 480, bottom: innerHeight };
}

/** New downloads fly from the page into |target|; |receive| plays the
 * button's short "caught it" response as each one lands (at once with
 * reduced motion or when the button is not on screen). */
export function useDownloadFlights(started: number, items: DownloadItem[], target: RefObject<HTMLElement | null>, receive: () => void) {
  const [flights, setFlights] = useState<Flight[]>([]);
  const next = useRef(0);
  useLayoutEffect(() => {
    const result = noteArrivals(arrivals, started, items);
    arrivals = result.state;
    if (!result.arrivals.length) return;
    const element = target.current;
    if (!element || !shown(element) || matchMedia('(prefers-reduced-motion: reduce)').matches) { receive(); return; }
    const box = element.getBoundingClientRect();
    const page = pageBox(), button = { left: box.left, top: box.top, right: box.right, bottom: box.bottom };
    const landing = Math.min(box.width, box.height) * .62;
    // Each file its own arc: a different spot on the page edge, bow and lean.
    setFlights(current => [...current, ...result.arrivals.map((arrival, index) => ({
      key: ++next.current, arrival, path: flightPath(page, button, randomVariation()), landing, delay: index * FLIGHT_STAGGER_MS,
    }))]);
    // Only a new count is a new download; the list also changes with progress.
  }, [started]);
  const land = (key: number) => setFlights(current => current.filter(flight => flight.key !== key));
  return flights.length ? createPortal(flights.map(flight => <FlyingFile key={flight.key} flight={flight} land={land} receive={receive} />), document.body) : null;
}

function FlyingFile({ flight, land, receive }: { flight: Flight; land: (key: number) => void; receive: () => void }) {
  const element = useRef<HTMLDivElement>(null);
  const callbacks = useRef({ land, receive }); callbacks.current = { land, receive };
  useLayoutEffect(() => {
    const duration = flightDuration(flight.path);
    const animation = element.current?.animate(flightKeyframes(flight.path, flight.landing),
      { duration, delay: flight.delay, easing: 'linear', fill: 'both' });
    if (!animation) return;
    const caught = setTimeout(() => callbacks.current.receive(), flight.delay + duration * CATCH_AT);
    animation.onfinish = () => callbacks.current.land(flight.key);
    return () => { clearTimeout(caught); animation.onfinish = null; animation.cancel(); };
  }, [flight]);
  const { id, name } = flight.arrival;
  return <div ref={element} className="download-flight" aria-hidden="true">
    {id !== undefined && name ? <FileIcon source="s" id={id} name={name} size={FLIGHT_ICON} ready={false} /> :
      <span className="file-icon" style={{ '--file-icon-size': `${FLIGHT_ICON}px`, '--file-hue': 220 } as CSSProperties}><span className="file-badge">FILE</span></span>}
  </div>;
}
