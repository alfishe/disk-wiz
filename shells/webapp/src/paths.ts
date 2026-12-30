// Pure helpers of App.tsx: engine path mapping and the fixed order of insight groups.

/** `C:\\x` or `\\\\server\\share`. The first characters tell, not a backslash somewhere in a name. */
export const isWindowsPath = (path: string) => /^([A-Za-z]:($|[\\/])|\\\\)/.test(path);

/** The word of a query for all that is in a folder of the snapshot, as query_in_folder() of the engine makes it. */
export const inFolder = (enginePath: string) => `in:"${enginePath.replace(/"/g, '""')}"`;

/** The folder that holds `path`, a path of the engine: a "/" is between its names on every system. */
export function engineFolderOf(path: string): string {
  const cut = path.lastIndexOf('/');
  return cut < 0 ? path : path.slice(0, cut) || '/';
}

/** The folder that holds `path`, an absolute path as toAbsolutePath gives it. */
export function folderOf(path: string): string {
  const windows = isWindowsPath(path);
  const cut = path.lastIndexOf(windows ? '\\' : '/');
  if (cut < 0) return path;
  const folder = path.slice(0, cut);
  if (windows) return /^[A-Za-z]:$/.test(folder) ? folder + '\\' : folder;
  return folder || '/';
}

export function toAbsolutePath(enginePath: string, volRootPath: string, _volRootName: string): string {
  if (!enginePath) return enginePath;
  const isWindows = isWindowsPath(volRootPath);
  // Elsewhere a backslash is a character of a name like any other.
  const slashes = (s: string) => isWindows ? s.replace(/\\/g, '/') : s;

  const p = slashes(enginePath);
  const rootPathNormalized = slashes(volRootPath);
  
  const isAbsolute = p.startsWith('/') || (isWindows && /^[A-Za-z]:/.test(p));
  
  let result: string;
  if (isAbsolute) {
    const normalizedBase = rootPathNormalized.endsWith('/') ? rootPathNormalized : rootPathNormalized + '/';
    const normalizedP = p.endsWith('/') ? p : p + '/';
    if (normalizedP.startsWith(normalizedBase)) {
      result = p;
    } else {
      const base = rootPathNormalized.endsWith('/') ? rootPathNormalized.slice(0, -1) : rootPathNormalized;
      result = base + p;
    }
  } else {
    // Extract the engine root name from the first segment of the engine path (e.g. "Projects")
    const firstSlash = p.indexOf('/');
    const engineRootName = firstSlash !== -1 ? p.substring(0, firstSlash) : p;
    
    if (p === engineRootName) {
      result = rootPathNormalized;
    } else {
      const relative = p.substring(engineRootName.length);
      const base = rootPathNormalized.endsWith('/') ? rootPathNormalized.slice(0, -1) : rootPathNormalized;
      result = base + relative;
    }
  }
  
  if (isWindows) {
    return result.replace(/\//g, '\\');
  }
  return result;
}

export function getAgeGroupRank(name: string): number {
  const n = name.toLowerCase();
  if (n.includes('≤ 1') || n.includes('<= 1') || n.includes('1 day') || n.includes('recent')) return 0;
  if (n.includes('1-7') || n.includes('1–7') || n.includes('1-7 days')) return 1;
  if (n.includes('7-30') || n.includes('7–30') || n.includes('7-30 days')) return 2;
  if (n.includes('30 days') || n.includes('30 days - 1 year') || n.includes('30 days – 1 year')) return 3;
  if (n.includes('> 1') || n.includes('>1') || n.includes('1 year')) return 4;
  return 5;
}

const SIZE_BUCKETS = ['huge', 'large', 'medium', 'small', 'tiny'];

/** A bucket is told by its first word: the limits in the labels overlap ("100 MB" ends one and starts the next). */
export function getSizeBucketRank(name: string): number {
  const rank = SIZE_BUCKETS.indexOf(name.toLowerCase().split(' ')[0]);
  return rank < 0 ? SIZE_BUCKETS.length : rank;
}
