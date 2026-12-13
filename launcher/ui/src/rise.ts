// How a page's sections come in, `delay` seconds after it opens.
// Android's web view paints every blurred section again at each frame, and a blur of 0 left on it at each frame of a
// scroll too: there they only fade in.
const android = (window as { __mhfPlatform?: string }).__mhfPlatform === 'android';

export const rise = (delay: number) => (android
  ? { initial: { opacity: 0 }, animate: { opacity: 1 }, transition: { duration: 0.2 } }
  : {
      initial: { opacity: 0, y: 18, filter: 'blur(6px)' },
      animate: { opacity: 1, y: 0, filter: 'blur(0px)' },
      transition: { duration: 0.6, delay, ease: [0.22, 1, 0.36, 1] as const },
    });

// How a page leaves for another.
export const leave = android
  ? { opacity: 0, transition: { duration: 0.08 } }
  : { opacity: 0, y: -10, filter: 'blur(4px)', transition: { duration: 0.18 } };
