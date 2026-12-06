import { afterAll, beforeAll, describe, expect, it } from 'vitest';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';

const root = process.cwd();
const scratch = mkdtempSync(path.join(tmpdir(), 'vespera-native-mod-deps-'));
const executable = path.join(scratch, process.platform === 'win32' ? 'native-mod-deps.exe' : 'native-mod-deps');
const compiler = process.env.CXX || (process.platform === 'win32' ? 'g++' : 'c++');
const available = spawnSync(compiler, ['--version'], { stdio: 'ignore' }).status === 0;

const suite = available ? describe : describe.skip;
suite('native Fabric dependency resolution regressions', () => {
  beforeAll(() => {
    execFileSync(compiler, ['-std=c++17', '-O2', '-I', path.join(root, 'native/src'),
      '-I', path.join(root, 'native/third_party'), path.join(root, 'tests/nativeModDependencyHarness.cpp'),
      '-o', executable]);
  });
  afterAll(() => rmSync(scratch, { recursive: true, force: true }));

  it('handles required/optional/incompatible/already-installed/transitive dependencies, ranges and Minecraft 1.21.4 selections', () => {
    const result = spawnSync(executable, [], { encoding: 'utf8' });
    expect(result.status, result.stderr || result.stdout).toBe(0);
    expect(result.stdout).toContain('12 native Fabric dependency regression groups passed');
  });
});
