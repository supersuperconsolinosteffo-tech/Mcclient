import { describe, expect, it } from 'vitest';
import {
  findDuplicateClasses,
  resolveMavenDependencyConflicts,
} from '../shared/mavenDependencyResolution';

// Source provenance: Mojang's 1.21.4 version metadata (skyrising/mc-versions
// data/version/1.21.4.json, commit 10daa7f5) declares org.ow2.asm:asm:9.6.
// Fabric Loader 0.16.10 tag fda9a7b84f0898f57b46fbbfda58795e7fa31cef declares the
// runtime installer library set in src/main/resources/fabric-installer.json and
// gradle.properties: all five org.ow2.asm modules are 9.7.1.
const mojang1214 = [
  { coordinate: 'org.ow2.asm:asm:9.6', source: 'Mojang' },
];
const fabric01610Asm = [
  'org.ow2.asm:asm:9.7.1',
  'org.ow2.asm:asm-analysis:9.7.1',
  'org.ow2.asm:asm-commons:9.7.1',
  'org.ow2.asm:asm-tree:9.7.1',
  'org.ow2.asm:asm-util:9.7.1',
].map((coordinate) => ({ coordinate, source: 'Fabric Loader' }));

const classes = (jarPath: string, classEntries: string[]) => ({ jarPath, classEntries });

describe('Maven dependency mediation and runtime duplicate-class validation', () => {
  it('reproduces ASM 9.6/9.7.1 duplicate and selects loader overlay by Maven identity', () => {
    const failureClasspath = findDuplicateClasses([
      classes('libraries/org/ow2/asm/asm/9.6/asm-9.6.jar', ['org/objectweb/asm/ClassReader.class']),
      classes('libraries/org/ow2/asm/asm/9.7.1/asm-9.7.1.jar', ['org/objectweb/asm/ClassReader.class']),
    ]);
    expect(failureClasspath).toEqual([{
      className: 'org/objectweb/asm/ClassReader.class',
      jars: [
        'libraries/org/ow2/asm/asm/9.6/asm-9.6.jar',
        'libraries/org/ow2/asm/asm/9.7.1/asm-9.7.1.jar',
      ],
    }]);

    const resolution = resolveMavenDependencyConflicts([...mojang1214, ...fabric01610Asm]);
    expect(resolution.dependencies.filter((entry) => entry.coordinate.includes(':asm:'))).toEqual([
      { coordinate: 'org.ow2.asm:asm:9.7.1', source: 'Fabric Loader' },
    ]);
    expect(resolution.replaced).toHaveLength(1);
  });

  it('resolves actual 1.21.4/Fabric 0.16.10 ASM library declarations consistently across all five modules', () => {
    const resolution = resolveMavenDependencyConflicts([...mojang1214, ...fabric01610Asm]);
    const asm = resolution.dependencies.filter((entry) => entry.coordinate.startsWith('org.ow2.asm:'));
    expect(asm.map((entry) => entry.coordinate)).toHaveLength(5);
    expect(asm.map((entry) => entry.coordinate)).toEqual(expect.arrayContaining([
      'org.ow2.asm:asm:9.7.1',
      'org.ow2.asm:asm-analysis:9.7.1',
      'org.ow2.asm:asm-commons:9.7.1',
      'org.ow2.asm:asm-tree:9.7.1',
      'org.ow2.asm:asm-util:9.7.1',
    ]));
    expect(new Set(asm.map((entry) => entry.source))).toEqual(new Set(['Fabric Loader']));
    const effectiveClasspath = asm.map((entry) => classes(entry.coordinate, [
      entry.coordinate.startsWith('org.ow2.asm:asm:') ? 'org/objectweb/asm/ClassReader.class' :
        `org/objectweb/asm/${entry.coordinate.split(':')[1]}/ASMModuleMarker.class`,
    ]));
    expect(findDuplicateClasses(effectiveClasspath)).toEqual([]);
  });

  it('does not discard separate classifier/extension artifacts or change unrelated version graphs', () => {
    const entries = [
      { coordinate: 'org.example:tool:1.0:tests@jar', source: 'Mojang' },
      { coordinate: 'org.example:tool:2.0:tests@jar', source: 'Fabric Loader' },
      { coordinate: 'org.example:tool:1.0:sources@zip', source: 'Mojang' },
      { coordinate: 'org.example:tool:1.0:linux-x64@jar', source: 'Mojang' },
      { coordinate: 'org.example:tool:1.0:windows-x64@jar', source: 'Mojang' },
    ];
    const resolved = resolveMavenDependencyConflicts(entries);
    expect(resolved.dependencies.map((entry) => entry.coordinate)).toEqual([
      'org.example:tool:2.0:tests@jar',
      'org.example:tool:1.0:sources@zip',
      'org.example:tool:1.0:linux-x64@jar',
      'org.example:tool:1.0:windows-x64@jar',
    ]);

    const otherGame = resolveMavenDependencyConflicts([
      { coordinate: 'org.example:unrelated:3.0', source: 'Mojang' },
      { coordinate: 'org.example:fabric-api:1.0', source: 'Fabric Loader' },
    ]);
    expect(otherGame.dependencies).toHaveLength(2);
  });

  it('fails on same-source version ambiguity instead of guessing and reports concrete JAR conflicts', () => {
    expect(() => resolveMavenDependencyConflicts([
      { coordinate: 'org.example:library:1.0', source: 'Fabric Loader' },
      { coordinate: 'org.example:library:2.0', source: 'Fabric Loader' },
    ])).toThrow(/Ambiguous Maven dependency metadata/);

    expect(findDuplicateClasses([
      classes('runtime-a.jar', ['com/example/Thing.class', 'META-INF/versions/21/com/example/Multi.class']),
      classes('runtime-b.jar', ['com/example/Thing.class', 'META-INF/versions/17/com/example/Multi.class']),
    ])).toEqual([
      { className: 'com/example/Thing.class', jars: ['runtime-a.jar', 'runtime-b.jar'] },
      { className: 'com/example/Multi.class', jars: ['runtime-a.jar', 'runtime-b.jar'] },
    ]);
  });

  it('ignores Jackson module descriptors in the reported 1.21.4/Fabric classpath but keeps real class conflicts', () => {
    const asmModules = [
      'asm', 'asm-analysis', 'asm-commons', 'asm-tree', 'asm-util',
    ];
    const asmJars = asmModules.map((module) =>
      `libraries/org/ow2/asm/${module}/9.7.1/${module}-9.7.1.jar`,
    );
    expect(asmJars).toHaveLength(5);
    expect(asmJars.every((jar) => jar.includes('/9.7.1/'))).toBe(true);
    expect(asmJars.some((jar) => jar.includes('/9.6/'))).toBe(false);

    const reportedClasspath = [
      classes('libraries/com/fasterxml/jackson/core/jackson-core.jar', [
        'module-info.class', 'com/fasterxml/jackson/core/JsonFactory.class',
        'META-INF/versions/9/module-info.class',
      ]),
      classes('libraries/com/fasterxml/jackson/core/jackson-databind.jar', [
        'module-info.class', 'com/fasterxml/jackson/databind/ObjectMapper.class',
        'META-INF/versions/17/module-info.class',
      ]),
      ...asmJars.map((jar, index) => classes(jar, [
        'module-info.class', `org/objectweb/asm/Module${index}.class`,
      ])),
    ];
    expect(findDuplicateClasses(reportedClasspath)).toEqual([]);

    expect(findDuplicateClasses([
      classes('jackson-core.jar', ['com/fasterxml/jackson/core/SharedRuntimeType.class']),
      classes('jackson-databind.jar', ['com/fasterxml/jackson/core/SharedRuntimeType.class']),
    ])).toEqual([{
      className: 'com/fasterxml/jackson/core/SharedRuntimeType.class',
      jars: ['jackson-core.jar', 'jackson-databind.jar'],
    }]);
  });

  it('normalizes valid multi-release variants but ignores invalid MR paths and descriptor variants', () => {
    expect(findDuplicateClasses([
      classes('mr-a.jar', [
        'META-INF/versions/9/module-info.class',
        'META-INF/versions/9/com/example/Versioned.class',
        'META-INF/versions/21/com/example/Versioned.class',
        'META-INF/versions/8/com/example/TooEarly.class',
        'META-INF/versions/nope/com/example/Malformed.class',
      ]),
      classes('mr-b.jar', [
        'META-INF/versions/17/module-info.class',
        'META-INF/versions/17/com/example/Versioned.class',
      ]),
    ])).toEqual([{
      className: 'com/example/Versioned.class',
      jars: ['mr-a.jar', 'mr-b.jar'],
    }]);
  });

});
