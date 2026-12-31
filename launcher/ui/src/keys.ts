// Keyboard bindings shown in Settings → Controls. A binding is a UI Events code ("KeyK", "ArrowLeft"...), which names
// the key's position and not the character printed on it: WASD keeps working the same way on AZERTY or QWERTZ. The
// native side stores them in launcher.json and hands them to the game (docs/07-launcher-ux.md section 5).

export interface KeyAction {
  id: string;
  label: string;
}

export const keyGroups: { title: string; actions: KeyAction[] }[] = [
  {
    title: 'Face buttons',
    actions: [
      { id: 'south', label: 'Cross' },
      { id: 'east', label: 'Circle' },
      { id: 'west', label: 'Square' },
      { id: 'north', label: 'Triangle' },
    ],
  },
  {
    title: 'Shoulders',
    actions: [
      { id: 'left_shoulder', label: 'L' },
      { id: 'right_shoulder', label: 'R' },
    ],
  },
  {
    title: 'Menu',
    actions: [
      { id: 'start', label: 'Start' },
      { id: 'select', label: 'Select' },
    ],
  },
  {
    title: 'D-pad',
    actions: [
      { id: 'up', label: 'Up' },
      { id: 'down', label: 'Down' },
      { id: 'left', label: 'Left' },
      { id: 'right', label: 'Right' },
    ],
  },
  {
    title: 'Analog stick',
    actions: [
      { id: 'stick_up', label: 'Forward' },
      { id: 'stick_down', label: 'Back' },
      { id: 'stick_left', label: 'Left' },
      { id: 'stick_right', label: 'Right' },
    ],
  },
];

// Keys the game keeps for itself, whatever the player binds (docs/07-launcher-ux.md section 5).
export const reservedKeys: Record<string, string> = {
  Escape: 'it opens the in-game menu.',
  F11: 'it switches fullscreen.',
};

// A 3DS game: the same buttons under the 3DS's names, by position as on a Nintendo pad (east A, south B, north X, west
// Y), the analog stick as the Circle Pad, and the keys and mouse buttons the 3DS runtime keeps for itself
// (platforms/3ds/runtime/play_main.cpp).
export const labels3ds: Record<string, string> = { south: 'B', east: 'A', west: 'Y', north: 'X' };
export const groupTitles3ds: Record<string, string> = { 'Analog stick': 'Circle Pad' };
export const reservedKeys3ds: Record<string, string> = {
  ...reservedKeys,
  F9: 'it changes the screens.',
  F10: 'it moves the small screen.',
  KeyF: 'it kicks.',
  KeyT: 'it works the target camera.',
  KeyP: 'it pauses.',
  Mouse1: 'it touches the touch screen.',
  Mouse2: 'it turns the camera.',
};

// A PS2 game: its controller has two buttons on each shoulder, and the triggers are L2 and R2.
export const labelsPs2: Record<string, string> = { left_shoulder: 'L1', right_shoulder: 'R1' };

// A Wii U game: the GamePad's names, by position as on the 3DS. The keys are the ones its runtime keeps for itself
// (platforms/wiiu/runtime/play_host.cpp).
export const labelsWiiu: Record<string, string> = { ...labels3ds, start: '+', select: '−' };
export const reservedKeysWiiu: Record<string, string> = {
  ...reservedKeys,
  F9: 'it changes the screens.',
  F10: 'it moves the small screen.',
  Mouse1: 'it touches the GamePad.',
  Mouse2: 'it turns the camera.',
};

// By a game's platform.
export const labelsOf: Record<string, Record<string, string>> = { '3ds': labels3ds, ps2: labelsPs2, wiiu: labelsWiiu };
export const reservedKeysOf: Record<string, Record<string, string>> = { '3ds': reservedKeys3ds, wiiu: reservedKeysWiiu };

const namedKeys: Record<string, string> = {
  ArrowUp: '↑',
  ArrowDown: '↓',
  ArrowLeft: '←',
  ArrowRight: '→',
  Enter: 'Enter',
  NumpadEnter: 'Num Enter',
  Backspace: 'Backspace',
  Delete: 'Delete',
  Space: 'Space',
  Tab: 'Tab',
  CapsLock: 'Caps Lock',
  ShiftLeft: 'Left Shift',
  ShiftRight: 'Right Shift',
  ControlLeft: 'Left Ctrl',
  ControlRight: 'Right Ctrl',
  AltLeft: 'Left Alt',
  AltRight: 'Right Alt',
  Mouse1: 'Left Click',
  Mouse2: 'Right Click',
  Mouse3: 'Middle Click',
  Mouse4: 'Mouse 4',
  Mouse5: 'Mouse 5',
  WheelUp: 'Wheel ↑',
  WheelDown: 'Wheel ↓',
};

// The name of a key as the player knows it: "K", "↑", "Left Shift", "Not set".
export function keyLabel(code: string): string {
  if (!code) return 'Not set';
  if (namedKeys[code]) return namedKeys[code];
  if (/^Key[A-Z]$/.test(code)) return code.slice(3);
  if (/^Digit[0-9]$/.test(code)) return code.slice(5);
  if (/^Numpad[0-9]$/.test(code)) return `Num ${code.slice(6)}`;
  if (/^F([1-9]|1[0-2])$/.test(code)) return code;
  return code.replace(/([a-z])([A-Z])/g, '$1 $2');
}
