import { useEffect, useSyncExternalStore, type ReactNode, type Ref } from 'react';
import { motion } from 'motion/react';
import { rise } from './rise';

// A section of the settings that folds away under its title, with a line that says what it holds while it is closed. The
// ones left open stay open the next time. A section can hold others (Subsection), which fold on their own.

const storageKey = 'mhf-open-sections';
let open = new Set<string>(read());
const mounted = new Set<string>();
const listeners = new Set<() => void>();

function read(): string[] {
  try {
    const saved: unknown = JSON.parse(localStorage.getItem(storageKey) ?? '[]');
    return Array.isArray(saved) ? saved.filter((id): id is string => typeof id === 'string') : [];
  } catch {
    return [];
  }
}

function change(ids: string[], show: boolean) {
  open = new Set(open);
  for (const id of ids) {
    if (show) open.add(id);
    else open.delete(id);
  }
  try {
    localStorage.setItem(storageKey, JSON.stringify([...open]));
  } catch { /* only for this visit then */ }
  listeners.forEach((l) => l());
}

const subscribe = (l: () => void) => { listeners.add(l); return () => { listeners.delete(l); }; };
const useOpen = () => useSyncExternalStore(subscribe, () => open);

export function openSection(id: string) {
  if (!open.has(id)) change([id], true);
}

const Chevron = () => <svg viewBox="0 0 24 24" width="20" height="20" fill="none" stroke="currentColor" strokeWidth="2" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true"><path d="m6 9 6 6 6-6" /></svg>;

export function Section({ id, title, summary, delay = 0.08, headingRef, holds, children }: {
  id: string;
  title: ReactNode;
  summary?: string;
  delay?: number;
  headingRef?: Ref<HTMLHeadingElement>;
  holds?: string[]; // the subsections inside, for "Open all" to open them too while this one is closed
  children: ReactNode;
}) {
  const shown = useOpen().has(id);
  const all = [id, ...(holds ?? [])].join(' ');
  useEffect(() => {
    const ids = all.split(' ');
    ids.forEach((i) => mounted.add(i));
    listeners.forEach((l) => l());
    return () => ids.forEach((i) => mounted.delete(i));
  }, [all]);
  return (
    <motion.div className={'glass section fold' + (shown ? ' open' : '')} {...rise(delay)}>
      <h3 ref={headingRef} tabIndex={headingRef ? -1 : undefined}>
        <button aria-expanded={shown} aria-controls={`section-${id}`} onClick={() => change([id], !shown)}>
          <span className="fold-title">{title}</span>
          {!shown && summary && <span className="fold-summary">{summary}</span>}
          <Chevron />
        </button>
      </h3>
      {shown && <div id={`section-${id}`}>{children}</div>}
    </motion.div>
  );
}

// A part of a section: named in its `holds`.
export function Subsection({ id, title, summary, children }: { id: string; title: string; summary?: string; children: ReactNode }) {
  const shown = useOpen().has(id);
  return (
    <div className={'fold sub' + (shown ? ' open' : '')}>
      <h4>
        <button aria-expanded={shown} aria-controls={`section-${id}`} onClick={() => change([id], !shown)}>
          <span className="fold-title">{title}</span>
          {!shown && summary && <span className="fold-summary">{summary}</span>}
          <Chevron />
        </button>
      </h4>
      {shown && <div id={`section-${id}`}>{children}</div>}
    </div>
  );
}

export function OpenAll() {
  const now = useOpen();
  const all = mounted.size > 0 && [...mounted].every((id) => now.has(id));
  return <button className="ghost open-all" onClick={() => change([...mounted], !all)}>{all ? 'Close all' : 'Open all'}</button>;
}
