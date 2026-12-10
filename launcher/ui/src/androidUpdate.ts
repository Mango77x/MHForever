import type { UpdateInfo } from './bridge';

// Android's update check: the launcher's own (launcher/native/updater.cpp) runs curl, which phones lack, and only
// Android itself may install an app. The page asks GitHub and offers the APK, which the browser downloads.

const parts = (version: string) => version.replace(/^v/i, '').split('.').map((n) => Number.parseInt(n, 10) || 0);

export function newer(candidate: string, current: string): boolean {
  const a = parts(candidate), b = parts(current);
  for (let i = 0; i < Math.max(a.length, b.length); ++i) {
    const difference = (a[i] ?? 0) - (b[i] ?? 0);
    if (difference !== 0) return difference > 0;
  }
  return false;
}

// The latest release when it is newer than `current` and has an APK; `page` is the APK itself.
export async function newerApk(current: string): Promise<UpdateInfo | null> {
  try {
    const reply = await fetch('https://api.github.com/repos/Mango77x/MHForever/releases/latest');
    if (!reply.ok) return null;
    const release: { tag_name?: string; assets?: { name: string; size: number; browser_download_url: string }[] } = await reply.json();
    const apk = release.assets?.find((a) => a.name.endsWith('-android-arm64.apk'));
    if (!release.tag_name || !apk || !apk.browser_download_url.startsWith('https://github.com/')) return null;
    if (!newer(release.tag_name, current)) return null;
    return { version: release.tag_name.replace(/^v/i, ''), page: apk.browser_download_url, size: apk.size };
  } catch {
    return null; // offline
  }
}
