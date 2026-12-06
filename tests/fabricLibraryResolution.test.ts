import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import zlib from 'node:zlib';
import { afterEach, describe, expect, it } from 'vitest';
import {
  findDuplicateClassesInRuntimeJars,
  MinecraftLauncherService,
  mavenCoordToRelPath,
  parseMavenCoordinate,
} from '../server/minecraftLauncherService';

const roots: string[] = [];
const sha1 = (data: Buffer | string) => crypto.createHash('sha1').update(data).digest('hex');
const manifestUrl = 'https://piston-meta.mojang.com/mc/game/version_manifest_v2.json';

function tempDir(): string {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'vespera-fabric-libs-'));
  roots.push(root);
  return root;
}

afterEach(() => {
  while (roots.length) fs.rmSync(roots.pop()!, { recursive: true, force: true });
});

function makeZip(entries: Array<{ name: string; bytes: Buffer }>): Buffer {
  const localRecords: Buffer[] = [];
  const centralRecords: Buffer[] = [];
  let offset = 0;
  for (const entry of entries) {
    const name = Buffer.from(entry.name);
    const body = zlib.deflateRawSync(entry.bytes);
    const localHeader = Buffer.alloc(30);
    localHeader.writeUInt32LE(0x04034b50, 0);
    localHeader.writeUInt16LE(20, 4);
    localHeader.writeUInt16LE(8, 8);
    localHeader.writeUInt32LE(body.length, 18);
    localHeader.writeUInt32LE(entry.bytes.length, 22);
    localHeader.writeUInt16LE(name.length, 26);
    const localRecord = Buffer.concat([localHeader, name, body]);
    localRecords.push(localRecord);

    const centralHeader = Buffer.alloc(46);
    centralHeader.writeUInt32LE(0x02014b50, 0);
    centralHeader.writeUInt16LE(20, 4);
    centralHeader.writeUInt16LE(20, 6);
    centralHeader.writeUInt16LE(8, 10);
    centralHeader.writeUInt32LE(body.length, 20);
    centralHeader.writeUInt32LE(entry.bytes.length, 24);
    centralHeader.writeUInt16LE(name.length, 28);
    centralHeader.writeUInt32LE(offset, 42);
    centralRecords.push(Buffer.concat([centralHeader, name]));
    offset += localRecord.length;
  }
  const central = Buffer.concat(centralRecords);
  const eocd = Buffer.alloc(22);
  eocd.writeUInt32LE(0x06054b50, 0);
  eocd.writeUInt16LE(entries.length, 8);
  eocd.writeUInt16LE(entries.length, 10);
  eocd.writeUInt32LE(central.length, 12);
  eocd.writeUInt32LE(offset, 16);
  return Buffer.concat([...localRecords, central, eocd]);
}

const settings = (gameDataDir: string) => ({
  gameDataDir,
  instancesDir: path.join(gameDataDir, 'instances'),
  concurrentDownloads: 4,
  bandwidthLimitMbps: 0,
  verifyFileHashes: true,
  keepLauncherOpen: true,
  minimizeToTrayOnLaunch: false,
  closeBehavior: 'keep_open' as const,
  updateChannel: 'stable' as const,
  autoCheckUpdates: true,
  autoBackupBeforeProfileUpdate: true,
  language: 'en-US' as const,
  customJvmExtraArgs: '',
  microsoftAzureClientId: '',
  crashRecoveryEnabled: true,
  firstLaunchCompleted: true,
});

describe('Fabric/Mojang Maven library resolution', () => {
  it('scans actual runtime JAR central directories and identifies both duplicate-class owners', () => {
    const root = tempDir();
    const asm96 = path.join(root, 'asm-9.6.jar');
    const asm971 = path.join(root, 'asm-9.7.1.jar');
    fs.writeFileSync(asm96, makeZip([{ name: 'org/objectweb/asm/ClassReader.class', bytes: Buffer.from('9.6') }]));
    fs.writeFileSync(asm971, makeZip([{ name: 'org/objectweb/asm/ClassReader.class', bytes: Buffer.from('9.7.1') }]));
    expect(findDuplicateClassesInRuntimeJars([asm96, asm971])).toEqual([{
      className: 'org/objectweb/asm/ClassReader.class',
      jars: [asm96, asm971],
    }]);
  });

  it('ignores root and multi-release module descriptors but still flags versioned runtime classes', () => {
    const root = tempDir();
    const jacksonCore = path.join(root, 'jackson-core.jar');
    const jacksonDatabind = path.join(root, 'jackson-databind.jar');
    fs.writeFileSync(jacksonCore, makeZip([
      { name: 'module-info.class', bytes: Buffer.from('module core') },
      { name: 'com/fasterxml/jackson/core/JsonFactory.class', bytes: Buffer.from('core') },
      { name: 'META-INF/versions/9/module-info.class', bytes: Buffer.from('module core 9') },
    ]));
    fs.writeFileSync(jacksonDatabind, makeZip([
      { name: 'module-info.class', bytes: Buffer.from('module databind') },
      { name: 'com/fasterxml/jackson/databind/ObjectMapper.class', bytes: Buffer.from('databind') },
      { name: 'META-INF/versions/17/module-info.class', bytes: Buffer.from('module databind 17') },
    ]));
    expect(findDuplicateClassesInRuntimeJars([jacksonCore, jacksonDatabind])).toEqual([]);

    const mrA = path.join(root, 'mr-a.jar');
    const mrB = path.join(root, 'mr-b.jar');
    fs.writeFileSync(mrA, makeZip([
      { name: 'META-INF/versions/9/module-info.class', bytes: Buffer.from('module a') },
      { name: 'META-INF/versions/9/com/example/Versioned.class', bytes: Buffer.from('a 9') },
      { name: 'META-INF/versions/21/com/example/Versioned.class', bytes: Buffer.from('a 21') },
      { name: 'META-INF/versions/8/com/example/Unsupported.class', bytes: Buffer.from('too early') },
    ]));
    fs.writeFileSync(mrB, makeZip([
      { name: 'META-INF/versions/17/module-info.class', bytes: Buffer.from('module b') },
      { name: 'META-INF/versions/17/com/example/Versioned.class', bytes: Buffer.from('b 17') },
    ]));
    expect(findDuplicateClassesInRuntimeJars([mrA, mrB])).toEqual([{
      className: 'com/example/Versioned.class',
      jars: [mrA, mrB],
    }]);
  });

  it('parses classifiers and explicit Maven extensions while rejecting unsafe coordinates', () => {
    expect(mavenCoordToRelPath('org.lwjgl:lwjgl:3.3.3:natives-windows')).toBe(
      'org/lwjgl/lwjgl/3.3.3/lwjgl-3.3.3-natives-windows.jar',
    );
    expect(mavenCoordToRelPath('net.fabricmc:intermediary:1.21.4:v2@zip')).toBe(
      'net/fabricmc/intermediary/1.21.4/intermediary-1.21.4-v2.zip',
    );
    expect(parseMavenCoordinate('net.fabricmc:fabric-loader:0.16.10').classifier).toBeUndefined();
    expect(() => mavenCoordToRelPath('../escape:artifact:1.0')).toThrow(/Invalid Maven coordinate/);
    expect(() => mavenCoordToRelPath('g:a:1:two:extra')).toThrow(/Invalid Maven coordinate/);
  });

  it.each(['1.21.4', '1.20.4'])('installs Fabric %s with profile libraries that omit SHA-1, deduplicates them, and verifies published hashes', async (versionId) => {
    const root = tempDir();
    const gameDataDir = path.join(root, 'minecraft');
    const clientJar = makeZip([{ name: 'net/minecraft/client/Main.class', bytes: Buffer.from('client class') }]);
    const assetIndex = Buffer.from(JSON.stringify({ objects: {} }));
    const mojLibrary = makeZip([{ name: 'org/lwjgl/Version.class', bytes: Buffer.from('lwjgl') }]);
    const mojLegacyLibrary = makeZip([{ name: 'org/example/Legacy.class', bytes: Buffer.from('legacy') }]);
    const loaderJar = makeZip([{ name: 'net/fabricmc/loader/impl/launch/knot/KnotClient.class', bytes: Buffer.from('loader') }]);
    const intermediaryJar = makeZip([{ name: 'mappings/mappings.tiny', bytes: Buffer.from('tiny v2') }]);
    const checksumJar = makeZip([{ name: 'example/Checksum.class', bytes: Buffer.from('checksum') }]);
    const checksum = sha1(checksumJar);
    const asmCoreJar = makeZip([{ name: 'org/objectweb/asm/ClassReader.class', bytes: Buffer.from('asm-core') }]);
    const asmModules = [
      'asm', 'asm-analysis', 'asm-commons', 'asm-tree', 'asm-util',
    ].map((artifact) => ({
      coordinate: `org.ow2.asm:${artifact}:9.7.1`,
      jar: makeZip([{ name: artifact === 'asm'
        ? 'org/objectweb/asm/ClassReader.class'
        : `org/objectweb/asm/${artifact}/ModuleMarker.class`, bytes: Buffer.from(artifact) }]),
    }));
    const repo = 'https://maven.fabricmc.net/';
    const coordinates = [
      { name: 'net.fabricmc:fabric-loader:0.16.10', url: repo },
      { name: `net.fabricmc:intermediary:${versionId}`, url: repo },
      { name: 'net.fabricmc:fabric-loader:0.16.10', url: repo }, // duplicate profile entry must resolve once
      { name: 'com.example:checksum-library:1.0.0', url: repo, sha1: checksum },
      ...asmModules.map(({ coordinate }) => ({ name: coordinate, url: repo })),
    ];
    const mojLibraries = [{
      name: 'org.lwjgl:lwjgl:3.3.3',
      downloads: { artifact: { path: 'org/lwjgl/lwjgl/3.3.3/lwjgl-3.3.3.jar', url: 'https://mock.test/mojang-lwjgl.jar', sha1: sha1(mojLibrary), size: mojLibrary.length } },
    }, {
      name: 'org.example:legacy-library:2.1.0',
      url: 'https://repo.mojang.test/maven/',
      downloads: { artifact: { path: 'org/example/legacy-library/2.1.0/legacy-library-2.1.0.jar', size: mojLegacyLibrary.length } },
    }];
    if (versionId === '1.21.4') {
      mojLibraries.push({
        name: 'org.ow2.asm:asm:9.6',
        downloads: { artifact: { path: 'org/ow2/asm/asm/9.6/asm-9.6.jar', url: 'https://mock.test/mojang-asm-9.6.jar', sha1: sha1(asmCoreJar), size: asmCoreJar.length } },
      } as (typeof mojLibraries)[number]);
    }
    const profileBytes = Buffer.from(JSON.stringify({
      id: `${versionId}-fabric-0.16.10`,
      inheritsFrom: versionId,
      mainClass: 'net.fabricmc.loader.impl.launch.knot.KnotClient',
      libraries: coordinates,
    }));
    const metadataBytes = Buffer.from(JSON.stringify({
      id: versionId,
      type: 'release',
      mainClass: 'net.minecraft.client.main.Main',
      javaVersion: { majorVersion: versionId === '1.21.4' ? 21 : 17 },
      downloads: { client: { url: `https://mock.test/${versionId}.jar`, sha1: sha1(clientJar), size: clientJar.length } },
      assetIndex: { id: `assets-${versionId}`, url: `https://mock.test/${versionId}-assets.json`, sha1: sha1(assetIndex), size: assetIndex.length },
      libraries: mojLibraries,
    }));
    const versionMetadataUrl = `https://mock.test/meta/${versionId}.json`;
    const profileUrl = `https://meta.fabricmc.net/v2/versions/loader/${versionId}/0.16.10/profile/json`;
    const artifactUrls: string[] = [];
    let invalidLoaderReplyOnce = true;
    const loaderArtifactUrl = `${repo}net/fabricmc/fabric-loader/0.16.10/fabric-loader-0.16.10.jar`;
    const artifactBodies = new Map<string, Buffer>([
      [loaderArtifactUrl, loaderJar],
      [`${repo}net/fabricmc/intermediary/${versionId}/intermediary-${versionId}.jar`, intermediaryJar],
      [`${repo}com/example/checksum-library/1.0.0/checksum-library-1.0.0.jar`, checksumJar],
      ...asmModules.map(({ coordinate, jar }) => {
        const [group, artifact, version] = coordinate.split(':');
        return [`${repo}${group.replaceAll('.', '/')}/${artifact}/${version}/${artifact}-${version}.jar`, jar] as const;
      }),
    ]);

    const fetchImpl: typeof fetch = async (input) => {
      const url = String(input);
      if (url === manifestUrl) return Response.json({
        latest: { release: versionId, snapshot: '25w09b' },
        versions: [{ id: versionId, type: 'release', url: versionMetadataUrl, sha1: sha1(metadataBytes), releaseTime: '2025-01-01T00:00:00+00:00' }],
      });
      if (url === versionMetadataUrl) return new Response(new Uint8Array(metadataBytes), { status: 200 });
      if (url === `https://mock.test/${versionId}-assets.json`) return new Response(new Uint8Array(assetIndex), { status: 200 });
      if (url === `https://mock.test/${versionId}.jar`) return new Response(new Uint8Array(clientJar), { status: 200 });
      if (url === 'https://mock.test/mojang-lwjgl.jar') return new Response(new Uint8Array(mojLibrary), { status: 200 });
      if (url === 'https://mock.test/mojang-asm-9.6.jar') return new Response(new Uint8Array(asmCoreJar), { status: 200 });
      if (url === 'https://repo.mojang.test/maven/org/example/legacy-library/2.1.0/legacy-library-2.1.0.jar') return new Response(new Uint8Array(mojLegacyLibrary), { status: 200 });
      if (url === profileUrl) return new Response(new Uint8Array(profileBytes), { status: 200 });
      const artifact = artifactBodies.get(url);
      if (artifact) {
        artifactUrls.push(url);
        if (url === loaderArtifactUrl && invalidLoaderReplyOnce) {
          invalidLoaderReplyOnce = false;
          return new Response(new Uint8Array(makeZip([{ name: 'unrelated.txt', bytes: Buffer.from('wrong content') }])), { status: 200 });
        }
        return new Response(new Uint8Array(artifact), { status: 200 });
      }
      return new Response('not found', { status: 404 });
    };

    const service = new MinecraftLauncherService(root, { fetchImpl, targetOs: 'windows' });
    const staleLoaderPath = path.join(gameDataDir, 'libraries', mavenCoordToRelPath('net.fabricmc:fabric-loader:0.16.10'));
    fs.mkdirSync(path.dirname(staleLoaderPath), { recursive: true });
    fs.writeFileSync(staleLoaderPath, 'corrupt cached file without a published checksum');
    const receipt = await service.installMinecraftVersion({
      versionId,
      loader: 'fabric',
      loaderVersion: '0.16.10',
      settings: settings(gameDataDir),
    });

    const loaderRel = mavenCoordToRelPath('net.fabricmc:fabric-loader:0.16.10');
    const intermediaryRel = mavenCoordToRelPath(`net.fabricmc:intermediary:${versionId}`);
    const checksumRel = mavenCoordToRelPath('com.example:checksum-library:1.0.0');
    const mojLegacyRel = mavenCoordToRelPath('org.example:legacy-library:2.1.0');
    const asm96Rel = mavenCoordToRelPath('org.ow2.asm:asm:9.6');
    const asm971Rels = asmModules.map(({ coordinate }) => mavenCoordToRelPath(coordinate));
    expect(receipt.loader).toBe('fabric');
    expect(receipt.javaMajor).toBe(versionId === '1.21.4' ? 21 : 17);
    expect(new Set(receipt.verifiedLibraries).size).toBe(receipt.verifiedLibraries.length);
    expect(receipt.verifiedLibraries).toEqual(expect.arrayContaining([loaderRel, intermediaryRel, checksumRel, mojLegacyRel, ...asm971Rels]));
    if (versionId === '1.21.4') expect(receipt.verifiedLibraries).not.toContain(asm96Rel);
    expect(artifactUrls.filter((url) => url.includes('/fabric-loader/'))).toHaveLength(2); // one malformed body retried; duplicate profile entry deduplicated
    expect(receipt.verifiedHashes?.[path.join('libraries', checksumRel)]).toBe(checksum);
    expect(receipt.verifiedHashes?.[path.join('libraries', loaderRel)]).toBeUndefined(); // no checksum was published in the profile
    expect(receipt.verifiedHashes?.[path.join('libraries', mojLegacyRel)]).toBeUndefined(); // Mojang omitted this optional artifact checksum
    expect(fs.existsSync(path.join(gameDataDir, 'libraries', loaderRel))).toBe(true);
    expect(fs.existsSync(path.join(gameDataDir, 'libraries', mojLegacyRel))).toBe(true);
    expect(service.getVersionInstallStatus(versionId, gameDataDir)).toBe('ready');
    if (versionId === '1.21.4') {
      const staleAsmPath = path.join(gameDataDir, 'libraries', asm96Rel);
      fs.mkdirSync(path.dirname(staleAsmPath), { recursive: true });
      fs.writeFileSync(staleAsmPath, asmCoreJar);
      const receiptPath = path.join(gameDataDir, 'versions', versionId, 'vespera-install-receipt.json');
      const staleReceipt = JSON.parse(fs.readFileSync(receiptPath, 'utf8'));
      staleReceipt.verifiedLibraries.push(asm96Rel);
      staleReceipt.verifiedLibraryIntegrity.push({
        path: path.join('libraries', asm96Rel),
        source: 'Mojang',
        coordinate: 'org.ow2.asm:asm:9.6',
      });
      fs.writeFileSync(receiptPath, JSON.stringify(staleReceipt));
      expect(service.getVersionInstallStatus(versionId, gameDataDir)).toBe('partially_downloaded');
      // Legacy valid artifact remains available on disk; the repaired receipt will exclude it from classpath.
      expect(fs.existsSync(staleAsmPath)).toBe(true);
    }
  });
});
