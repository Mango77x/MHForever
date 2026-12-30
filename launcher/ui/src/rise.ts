// Crisp, Capcom-snappy section entrance (100-160ms) without costly CSS blur repaints on WebKitGTK / Android.
const android = typeof window !== 'undefined' && (window as { __mhfPlatform?: string }).__mhfPlatform === 'android';

export const rise = (delay: number) => (android
  ? { initial: { opacity: 0 }, animate: { opacity: 1 }, transition: { duration: 0.1 } }
  : {
      initial: { opacity: 0, y: 6 },
      animate: { opacity: 1, y: 0 },
      transition: { duration: 0.16, delay: Math.min(delay * 0.35, 0.08), ease: [0.22, 1, 0.36, 1] as const },
    });

export const leave = android
  ? { opacity: 0, transition: { duration: 0.06 } }
  : { opacity: 0, y: -4, transition: { duration: 0.08 } };
