export interface MavenCoordinate {
  group: string;
  artifact: string;
  version: string;
  classifier?: string;
  extension: string;
}

export function parseMavenCoordinate(coordinate: string): MavenCoordinate {
  const [rawCoordinate, rawExtension, ...extra] = coordinate.split('@');
  if (extra.length > 0) throw new Error(`Invalid Maven coordinate "${coordinate}".`);
  const parts = rawCoordinate.split(':');
  if ((parts.length !== 3 && parts.length !== 4) || parts.some((part) => !part)) {
    throw new Error(`Invalid Maven coordinate "${coordinate}".`);
  }
  const [group, artifact, version, classifier] = parts;
  const extension = rawExtension || 'jar';
  if (!/^[A-Za-z0-9_.-]+$/.test(group) || !/^[A-Za-z0-9_.+-]+$/.test(artifact) ||
      !/^[A-Za-z0-9_.+-]+$/.test(version) || (classifier !== undefined && !/^[A-Za-z0-9_.+-]+$/.test(classifier)) ||
      !/^[A-Za-z0-9_.-]+$/.test(extension)) {
    throw new Error(`Invalid Maven coordinate "${coordinate}".`);
  }
  return { group, artifact, version, classifier, extension };
}

/** Maven conflict identity is group:artifact:classifier:extension; version is mediated separately. */
export function mavenConflictKey(coordinate: string): string {
  const parsed = parseMavenCoordinate(coordinate);
  return `${parsed.group}:${parsed.artifact}:${parsed.classifier ?? ''}@${parsed.extension}`;
}

export interface MavenDependencyEntry {
  coordinate: string;
  source: string;
}

export interface MavenDependencyResolution<T extends MavenDependencyEntry> {
  dependencies: T[];
  replaced: Array<{ omitted: T; selected: T }>;
  duplicates: T[];
}

/**
 * Mediate version conflicts in a merged base-version + loader-profile dependency list.
 * Later sources may explicitly override an inherited dependency with the same Maven identity.
 * A source may not publish two different versions of the same identity: that is ambiguous
 * metadata and is rejected rather than guessed. Entries without Maven coordinates are retained.
 */
export function resolveMavenDependencyConflicts<T extends MavenDependencyEntry>(
  entries: readonly T[],
  sourcePriority: Readonly<Record<string, number>> = { Mojang: 0, 'Fabric Loader': 1 },
): MavenDependencyResolution<T> {
  const resolved: T[] = [];
  const indexByKey = new Map<string, number>();
  const replaced: Array<{ omitted: T; selected: T }> = [];
  const duplicates: T[] = [];

  for (const entry of entries) {
    if (!entry.coordinate) {
      resolved.push(entry);
      continue;
    }
    const parsed = parseMavenCoordinate(entry.coordinate);
    const key = mavenConflictKey(entry.coordinate);
    const currentIndex = indexByKey.get(key);
    if (currentIndex === undefined) {
      indexByKey.set(key, resolved.length);
      resolved.push(entry);
      continue;
    }

    const current = resolved[currentIndex];
    const currentCoordinate = parseMavenCoordinate(current.coordinate);
    if (currentCoordinate.version === parsed.version) {
      if (current.source === entry.source) {
        duplicates.push(entry);
        continue;
      }
      const currentPriority = sourcePriority[current.source] ?? 0;
      const nextPriority = sourcePriority[entry.source] ?? currentPriority;
      if (nextPriority > currentPriority) {
        replaced.push({ omitted: current, selected: entry });
        resolved[currentIndex] = entry;
      } else {
        replaced.push({ omitted: entry, selected: current });
      }
      continue;
    }

    if (current.source === entry.source) {
      throw new Error(
        `Ambiguous Maven dependency metadata for ${key}: ${current.coordinate} and ${entry.coordinate} are both declared by ${entry.source}.`,
      );
    }
    const currentPriority = sourcePriority[current.source] ?? 0;
    const nextPriority = sourcePriority[entry.source] ?? currentPriority;
    if (nextPriority === currentPriority) {
      throw new Error(
        `Conflicting Maven dependency versions for ${key}: ${current.coordinate} (${current.source}) and ${entry.coordinate} (${entry.source}) have equal precedence.`,
      );
    }
    if (nextPriority > currentPriority) {
      replaced.push({ omitted: current, selected: entry });
      resolved[currentIndex] = entry;
    } else {
      replaced.push({ omitted: entry, selected: current });
    }
  }

  return { dependencies: resolved, replaced, duplicates };
}

export interface ClasspathJarEntries {
  jarPath: string;
  classEntries: readonly string[];
}

export interface DuplicateClassFinding {
  className: string;
  jars: [string, string];
}

/** Generic duplicate class detection, independent of artifact names or package families. */
export function findDuplicateClasses(jars: readonly ClasspathJarEntries[]): DuplicateClassFinding[] {
  const ownerByClass = new Map<string, string>();
  const emittedPairs = new Set<string>();
  const findings: DuplicateClassFinding[] = [];
  for (const jar of jars) {
    for (const rawEntry of jar.classEntries) {
      const entry = rawEntry.replace(/\\/g, '/').replace(/^\/+/, '');
      if (!entry.endsWith('.class')) continue;

      let logical = entry;
      if (entry.startsWith('META-INF/versions/')) {
        const match = /^META-INF\/versions\/([^/]+)\/(.+)$/.exec(entry);
        if (!match || !/^[0-9]+$/.test(match[1]) || Number(match[1]) < 9) continue;
        // Multiple versioned variants in one MR JAR represent one logical class, not duplicates.
        logical = match[2];
      }
      if (logical === 'module-info.class' || logical.endsWith('/module-info.class')) continue;

      const owner = ownerByClass.get(logical);
      if (owner && owner !== jar.jarPath) {
        const pairKey = JSON.stringify([logical, owner, jar.jarPath]);
        if (!emittedPairs.has(pairKey)) {
          emittedPairs.add(pairKey);
          findings.push({ className: logical, jars: [owner, jar.jarPath] });
        }
      } else {
        ownerByClass.set(logical, jar.jarPath);
      }
    }
  }
  return findings;
}
