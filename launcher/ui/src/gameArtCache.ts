import { useEffect, useState } from 'react';
import { api } from './bridge';

export type ArtKind = 'cover' | 'banner';

type CacheEntry = {
  version: number;
  url: string;
};

// The cover/banner files live in the launcher's data folder. The UI fetches them once per version and caches them
// here, so a settings change never carries the image bytes again, while background artwork updates always refresh.
const cache = new Map<string, CacheEntry>();
const key = (discId: string, kind: ArtKind) => `${discId}:${kind}`;

export async function getGameArt(discId: string, kind: ArtKind, version?: number): Promise<string | undefined> {
  if (!discId) return undefined;
  const k = key(discId, kind);
  const cached = cache.get(k);
  if (cached && (version === undefined || cached.version === version)) return cached.url;
  const url = await api.mhf_getGameArt(discId, kind);
  if (url) cache.set(k, { version: version ?? cached?.version ?? 0, url });
  else cache.delete(k);
  return url || undefined;
}

export function clearGameArt(discId: string, kind?: ArtKind) {
  if (!kind) {
    cache.delete(key(discId, 'cover'));
    cache.delete(key(discId, 'banner'));
  } else {
    cache.delete(key(discId, kind));
  }
}

export function useGameArt(discId: string | undefined, kind: ArtKind, has: boolean, version?: number): string | undefined {
  const expected = version ?? 0;
  const [url, setUrl] = useState<string | undefined>(() => {
    if (!discId || !has) return undefined;
    const cached = cache.get(key(discId, kind));
    return cached && cached.version === expected ? cached.url : undefined;
  });
  useEffect(() => {
    if (!discId || !has) {
      setUrl(undefined);
      return;
    }
    const cached = cache.get(key(discId, kind));
    if (cached && cached.version === expected) {
      setUrl(cached.url);
      return;
    }
    let cancelled = false;
    getGameArt(discId, kind, expected).then((next) => {
      if (!cancelled) setUrl(next);
    });
    return () => { cancelled = true; };
  }, [discId, kind, has, expected]);
  return url;
}
