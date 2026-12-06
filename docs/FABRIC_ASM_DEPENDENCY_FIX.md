# Fabric 1.21.4 / Loader 0.16.10 ASM classpath conflict

## Root cause and provenance

The original Fabric stderr found two JARs that both defined `org/objectweb/asm/ClassReader.class`:

- `org/ow2/asm/asm/9.6/asm-9.6.jar`
- `org/ow2/asm/asm/9.7.1/asm-9.7.1.jar`

The two metadata sources have been traced:

1. **ASM 9.6 — Mojang's inherited Minecraft metadata.** The Minecraft 1.21.4 version JSON library declaration is `org.ow2.asm:asm:9.6`. The version metadata mirror at [`skyrising/mc-versions`, commit `10daa7f513cc8e39ad8bdf2116e8d1ae35017eb8`, `data/version/1.21.4.json`](https://github.com/skyrising/mc-versions/blob/10daa7f513cc8e39ad8bdf2116e8d1ae35017eb8/data/version/1.21.4.json) lists that coordinate.
2. **ASM 9.7.1 — Fabric Loader 0.16.10's loader profile/runtime metadata.** Fabric Loader tag `0.16.10`, commit [`fda9a7b84f0898f57b46fbbfda58795e7fa31cef`](https://github.com/FabricMC/fabric-loader/tree/fda9a7b84f0898f57b46fbbfda58795e7fa31cef), sets `asm_version = 9.7.1` in `gradle.properties` and declares the runtime installer libraries in `src/main/resources/fabric-installer.json`.

The Fabric metadata's ASM modules are `asm`, `asm-analysis`, `asm-commons`, `asm-tree`, and `asm-util`, all 9.7.1. This matches Fabric Loader's runtime dependency declarations, rather than a guessed version preference.

## Why both reached Java

The native installer combined Mojang version libraries with Fabric profile libraries, then deduplicated by destination path. The Maven paths contain the version, so `asm-9.6.jar` and `asm-9.7.1.jar` are different destinations. No conflict mediation by Maven identity (`group:artifact:classifier@extension`) occurred. Both paths consequently entered the receipt's `verifiedLibraries`, and native launch preparation appended every receipt entry to the `-cp` value. The Node service had the same behavior: its path-level deduplication treated different versions as unrelated files.

This is an inherited-base/profile overlay issue, not a corrupt-JAR issue. Both artifacts can remain valid in the user's cache; the incorrect action was placing both on the runtime classpath.

## ASM conflict fix

- Added a shared TypeScript resolver and a native C++ Maven identity resolver. Conflict identity includes group, artifact, classifier, and extension; version is mediated separately.
- Merge semantics follow the Minecraft base-version + Fabric-loader-profile relationship: Fabric profile declarations override the inherited Mojang declaration for the same Maven identity. Distinct classifiers/extensions remain independent. Conflicting versions declared at equal precedence fail with an explicit ambiguity error rather than an arbitrary choice.
- Both installers mediate the runtime library set before downloads and receipt creation. The classpath receipt therefore contains Fabric's selected `asm:9.7.1`, and the other four Fabric ASM modules at 9.7.1, not inherited ASM 9.6. Other library groups and module artifacts are retained.
- Old receipts are re-evaluated for Maven conflicts. A stale receipt is marked not-ready so normal launch preparation rebuilds the receipt using existing valid cached assets and libraries. The old ASM 9.6 file is not deleted; it is simply excluded from the regenerated Fabric runtime classpath.
- Before native process creation, a ZIP central-directory scan checks runtime JARs for duplicate runtime `.class` entries, independent of Maven coordinates or library names.

No Minecraft launch arguments were changed. Vanilla has no Fabric overlay and keeps Mojang's metadata-selected library versions.

## Follow-up: `module-info.class` false positive

The supplied follow-up diagnostic reports a different problem: Jackson Core and Jackson Databind both have `module-info.class`, while ASM 9.6 is absent and the Fabric ASM 9.7.1 set remains present. The referenced JSON attachment was not available in the workspace, so the regression fixture uses the facts and library names provided in the report rather than claiming a byte-for-byte parse of that file.

The native scanner intended to ignore module descriptors, but its suffix test used an off-by-one length for `/module-info.class`. In a multi-release JAR, it first saw `META-INF/versions/<N>/module-info.class`; the faulty suffix check let it through, then normalization reduced the path to `module-info.class`, which was incorrectly reported as a duplicate. This check now normalizes valid multi-release paths first and correctly filters `module-info.class` as a per-JAR module descriptor. Ordinary runtime class conflicts still fail validation.

Versioned classes under `META-INF/versions/<N>/` are compared by their logical class path. Valid Java multi-release levels (integer N >= 9) are normalized; malformed or unsupported version directories are ignored. Variants in one archive do not self-conflict, while matching classes in different JARs remain a conflict. Diagnostic findings retain the logical class name and both owning JAR paths.

## Regression coverage and resolved ASM set

- `tests/mavenDependencyResolution.test.ts` covers the described Jackson descriptor-only collision, ordinary duplicate classes, multi-release descriptors and classes, invalid MR levels, and the reported 1.21.4/Fabric 0.16.10 classpath facts.
- `tests/fabricLibraryResolution.test.ts` scans synthetic ZIP/JAR central directories through the production Node scanner, checks harmless root and versioned module descriptors, and confirms versioned ordinary class collisions remain visible.
- `tests/launchCommandHarness.cpp` exercises the native scanner against synthetic JAR central directories, checks actionable owner paths, and verifies Maven mediation retains only the five intended ASM modules.
- The Fabric install regression for Minecraft 1.21.4 verifies the receipt excludes inherited ASM 9.6 and contains all five ASM 9.7.1 artifacts. Cached 9.6 files are preserved.

The intended 1.21.4 Fabric ASM set remains:

```
org.ow2.asm:asm:9.7.1
org.ow2.asm:asm-analysis:9.7.1
org.ow2.asm:asm-commons:9.7.1
org.ow2.asm:asm-tree:9.7.1
org.ow2.asm:asm-util:9.7.1
```

## Verification boundary

For this follow-up, the focused TypeScript tests passed (11 tests across the Fabric and Maven-resolution files), TypeScript type-check passed, and the native C++ launch/classpath harness compiled and passed. The full suite reported 57 passing tests and one environment failure because Java is not installed (`java: command not found`); the Kotlin test suite also could not run for the same reason. The Windows x64 v1.2.5 installer cross-build and artifact verifier passed.

This workspace is Linux x86_64 and has no Windows runtime or the user's Minecraft profile. Actual Windows process creation, the user's generated classpath scan, Java starting, Fabric proceeding beyond `Knot.<clinit>`, and Minecraft reaching the main menu are **NOT TESTED** here. Regression tests and a valid PE cross-build are not runtime proof. No Minecraft installation, cache, assets, profile, or account data was modified by these tests/builds.
