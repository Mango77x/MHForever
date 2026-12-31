// The advanced controls as the page works with them (core/host/actions.hpp does the same in the game): bindings by action,
// "ShiftLeft+KeyF@hold|pad.west", on top of the simple buttons.

import type { GameAction, Settings } from './bridge';

export type ActionMap = Record<string, string>;
export type Mode = '' | 'hold' | 'double' | 'toggle';
export interface Binding {
  inputs: string[]; // held together
  mode: Mode;
}

export const modes: { id: Mode; label: string }[] = [
  { id: '', label: 'press' },
  { id: 'hold', label: 'hold' },
  { id: 'double', label: 'double tap' },
  { id: 'toggle', label: 'on and off' },
];

export type Device = 'keys' | 'pad' | 'touch';
// A button on the touch screen is an input of its own, named after the action it was put there for.
export const deviceOf = (b: Binding): Device => b.inputs.every((i) => i.startsWith('pad.')) ? 'pad' : b.inputs[0].startsWith('touch.') ? 'touch' : 'keys';
export const touchButton = (action: GameAction): Binding => ({ inputs: [`touch.${action.id}`], mode: '' });

export function parse(text: string): Binding[] {
  return text.split('|').filter(Boolean).map((part) => {
    const [inputs, mode = ''] = part.split('@');
    return { inputs: inputs.split('+').filter(Boolean), mode: mode as Mode };
  }).filter((b) => b.inputs.length > 0);
}

export const format = (list: Binding[]) => list.map((b) => b.inputs.join('+') + (b.mode ? `@${b.mode}` : '')).join('|');

// The same inputs, whatever the order they went down in.
export const sameInputs = (a: string[], b: string[]) => a.length === b.length && a.every((i) => b.includes(i));

// The bindings an action has: its own or, for a weapon's, those of the one it stands in for.
export function bindingsOf(action: GameAction, map: ActionMap): { list: Binding[]; inherited: boolean } {
  if (action.id in map) return { list: parse(map[action.id]), inherited: false };
  if (action.base && action.base in map) return { list: parse(map[action.base]), inherited: true };
  return { list: [], inherited: false };
}

// Whether both can be asked for at one moment, so that one input would do the two. A weapon's own action takes the place
// of the general one.
function together(a: GameAction, b: GameAction): boolean {
  if (a.id === b.id || (a.when & b.when) === 0) return false;
  return a.weapon === b.weapon;
}

export function clash(actions: GameAction[], map: ActionMap, action: GameAction, binding: Binding): GameAction | undefined {
  return actions.find((other) => together(action, other) &&
    bindingsOf(other, map).list.some((b) => b.mode === binding.mode && sameInputs(b.inputs, binding.inputs)));
}

// What the simple buttons give an action, for the page to show: the key and the controller button that already do it.
// The buttons a PSP does not have are where they are for good, whatever the player bound.
const fixed: Record<string, [string, string]> = {
  l2: ['KeyZ', 'left_trigger'], r2: ['KeyC', 'right_trigger'], l3: ['KeyF', 'left_stick'], r3: ['KeyT', 'right_stick'],
  kick: ['KeyF', 'left_stick'], target: ['KeyT', 'right_stick'],
};
export function simpleBinding(action: GameAction, simple: Record<string, string>, device: 'keys' | 'pad'): string[] | null {
  if (action.command === 'wishlist') return device === 'keys' ? ['KeyY'] : null;
  if (action.command === 'chat') return device === 'keys' ? ['KeyT'] : null;
  if (!action.simple.length) return null;
  const inputs: string[] = [];
  for (const button of action.simple) {
    if (device === 'pad' && button.startsWith('stick_')) {
      if (!simple.stick) return null;
      inputs.push(`${simple.stick}.${button}`);
      continue;
    }
    if (button in fixed) {
      inputs.push(device === 'pad' ? `pad.${fixed[button][1]}` : fixed[button][0]);
      continue;
    }
    const value = simple[button];
    if (!value) return null;
    inputs.push(device === 'pad' ? `pad.${value.split('+')[0]}` : value); // here '+' joins alternatives
  }
  return inputs;
}

// An input that an action of the same moment uses no longer does what its simple button did.
export function taken(actions: GameAction[], map: ActionMap, action: GameAction, inputs: string[]): boolean {
  if (action.command && action.id in map) return true; // the chat's own key goes once it has bindings
  return actions.some((other) => (action.when & other.when) !== 0 && other.id !== action.base &&
    (other.weapon < 0 || other.weapon === action.weapon) &&
    bindingsOf(other, map).list.some((b) => b.inputs.some((i) => inputs.includes(i))));
}

export function setBindings(map: ActionMap, action: GameAction, list: Binding[]): ActionMap {
  const next = { ...map };
  // Emptied by the player, a weapon's action stays empty instead of taking those of every weapon again.
  if (list.length > 0 || (action.base && action.base in map)) next[action.id] = format(list);
  else delete next[action.id];
  return next;
}

export function presetMap(actions: GameAction[]): ActionMap {
  return Object.fromEntries(actions.filter((a) => a.preset).map((a) => [a.id, a.preset]));
}

const sameMap = (a: ActionMap, b: ActionMap) => {
  const ids = Object.keys(a);
  return ids.length === Object.keys(b).length && ids.every((id) => a[id] === b[id]);
};

export type Layout = 'original' | 'keyboard' | 'custom';
export function layoutOf(actions: GameAction[], map: ActionMap): Layout {
  if (Object.keys(map).length === 0) return 'original';
  return sameMap(map, presetMap(actions)) ? 'keyboard' : 'custom';
}

// What the "Keyboard and mouse" layout changes: the keys of every action, and the camera under the mouse. The controller's
// and the touch screen's stay.
export function keyboardLayout(actions: GameAction[], map: ActionMap): Partial<Settings> {
  const next = presetMap(actions);
  for (const action of actions) {
    const kept = parse(map[action.id] ?? '').filter((b) => deviceOf(b) !== 'keys');
    if (kept.length > 0) next[action.id] = [next[action.id], format(kept)].filter(Boolean).join('|');
  }
  return { actions: next, mouseCamera: true };
}

// One weapon's bindings for another: by the part they play (the main attack, the guard), as each has its own moves.
export function copyWeapon(actions: GameAction[], map: ActionMap, from: number, to: number[]): ActionMap {
  let next = { ...map };
  const role = (a: GameAction) => a.base || a.id.slice(a.id.indexOf('.') + 1);
  for (const source of actions.filter((a) => a.weapon === from)) {
    for (const target of actions.filter((a) => to.includes(a.weapon) && role(a) === role(source))) {
      if (source.id in map) next = { ...next, [target.id]: map[source.id] };
      else delete next[target.id];
    }
  }
  return next;
}
