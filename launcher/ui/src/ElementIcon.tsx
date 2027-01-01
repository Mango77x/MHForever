import type { CSSProperties, ReactNode } from 'react';
import type { Element } from './bridge';

// The five elements, drawn here (not the games' pictures) so that they are the same in every game's wiki: a white sign on a
// disc of the element's colour, 24 units wide.
const elements: Record<Element, { name: string; colour: string; sign: ReactNode }> = {
  fire: { name: 'fire', colour: '#d9401f', sign: <path d="M12.6 4.2c.5 2.9 4.9 4.9 4.9 9.3a5.5 5.5 0 0 1-11 0c0-2 1-3.5 2.2-4.6.1 1.3.6 2.1 1.4 2.5-.2-2.7.6-5.4 2.5-7.2z" /> },
  water: { name: 'water', colour: '#1f74d1', sign: <path d="M12 4.3c2.7 3.5 5 6.3 5 9.1a5 5 0 0 1-10 0c0-2.8 2.3-5.6 5-9.1z" /> },
  thunder: { name: 'thunder', colour: '#c99700', sign: <path d="M13.7 4 7 13.3h4L9.9 20 17 10.4h-4.2z" /> },
  ice: { name: 'ice', colour: '#2aa3b8', sign: <path d="M12 4.5v15M5.5 8.25l13 7.5M18.5 8.25l-13 7.5M10 5.7l2 1.7 2-1.7M10 18.3l2-1.7 2 1.7" fill="none" stroke="#fff" strokeWidth="1.9" strokeLinecap="round" strokeLinejoin="round" /> },
  dragon: { name: 'dragon', colour: '#7a3fb5', sign: <path d="M4.5 5c.4 4 1.9 6.6 3.9 8.1l1.3 5.9h4.6l1.3-5.9c2-1.5 3.5-4.1 3.9-8.1-2.5 1.3-4 3-4.7 4.9H9.2C8.5 8 7 6.3 4.5 5z" /> },
};

export function ElementIcon({ element, size, style }: { element: Element; size: number; style?: CSSProperties }) {
  const { colour, sign } = elements[element];
  return (
    <svg width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" style={{ display: 'block', flexShrink: 0, ...style }}>
      <circle cx="12" cy="12" r="11" fill={colour} stroke="rgba(0,0,0,0.65)" strokeWidth="1.6" />
      <g fill="#fff">{sign}</g>
    </svg>
  );
}

export const weaknessText = (weakness: Element[]) => `Weak to ${weakness.map((e) => elements[e].name).join(' and ')}`;
