# Fabric 1.21.4 / Loader 0.16.10 ASM classpath conflict

## Root cause and provenance

The supplied Fabric stderr is decisive: Fabric Loader's `LoaderUtil.verifyClasspath` found two JARs that both define `org/objectweb/asm/ClassReader.class`:

- `org/ow2/asm/asm/9.6/asm-9.6.jar`
- `org/ow2/asm/asm/9.7.1/asm-9.7.1.jar`

The two metadata sources have now been traced:

1. **ASM 9.6 — Mojang's inherited Minecraft metadata.** The Minecraft 1.21.4 version JSON library declaration is `org.ow2.asm:asm:9.6`. The version metadata mirror at [`skyrising/mc-versions`, commit `10daa7f513cc8e39ad8bdf2116e8d1ae35017eb8`, `data/version/1.21.4.json`](https://github.com/skyrising/mc-versions/blob/10daa7f513cc8e39ad8bdf2116e8d1ae35017eb8/data/version/1.21.4.json) lists that coordinate. The user-provided stderr independently confirms the corresponding cached JAR was present.
2. **ASM 9.7.1 — Fabric Loader 0.16.10's loader profile/runtime metadata.** Fabric Loader tag `0.16.10`, commit [`fda9a7b84f0898f57b46fbbfda58795e7fa31cef`](https://github.com/FabricMC/fabric-loader/tree/fda9a7b84f0898f57b46fbbfda58795e7fa31cef), sets `asm_version = 9.7.1` in `gradle.properties` and declares the runtime installer libraries in `src/main/resources/fabric-installer.json`.

The Fabric metadata's ASM modules are `asm`, `asm-analysis`, `asm-commons`, `asm-tree`, and `asm-util`, all 9.7.1. This matches Fabric Loader's runtime dependency declarations, rather than a guessed version preference.

## Why both reached Java

The native installer combined Mojang version libraries with Fabric profile libraries, then deduplicated by destination path. The Maven paths contain the version, so `asm-9.6.jar` and `asm-9.7.1.jar` are different destinations. No conflict mediation by Maven identity (`group:artifact:classifier@extension`) occurred. Both paths consequently entered the receipt's `verifiedLibraries`, and native launch preparation appended every receipt entry to the `-cp` value. The Node service had the same behavior: its path-level deduplication treated different versions as unrelated files.

This is an inherited-base/profile overlay issue, not a corrupt-JAR issue. Both artifacts can remain valid in the user's cache; the incorrect action was placing both on the runtime classpath.

## Fix

- Added a shared TypeScript resolver and a native C++ Maven identity resolver. Conflict identity includes group, artifact, classifier, and extension; version is mediated separately.
- Merge semantics follow the Minecraft base-version + Fabric-loader-profile relationship: Fabric profile declarations override the inherited Mojang declaration for the same Maven identity. Distinct classifiers/extensions remain independent. Conflicting versions declared at equal precedence (especially within one source) fail with an explicit ambiguity error rather than an arbitrary choice.
- Both installers mediate the runtime library set **before** downloads and receipt creation. The classpath receipt therefore contains Fabric's selected `asm:9.7.1`, and the other four Fabric ASM modules at 9.7.1, not inherited ASM 9.6. Other library groups and module artifacts are retained.
- Old receipts are re-evaluated for Maven conflicts. A stale receipt is marked not-ready so normal launch preparation rebuilds the receipt using existing valid cached assets and libraries. The old ASM 9.6 file is not deleted; it is simply excluded from the regenerated Fabric runtime classpath.
- Before native process creation, a ZIP central-directory scan checks all runtime JARs for duplicate `.class` entries, independent of Maven coordinates or library names. A conflict blocks process start and records the class name and both JAR paths in launch diagnostics. This also catches duplicate classes not represented by a same-coordinate version conflict.

No Minecraft launch arguments were changed. Vanilla has no Fabric overlay and keeps Mojang's metadata-selected library versions.

## Regression coverage and observed resolution

- `tests/mavenDependencyResolution.test.ts`: verifies the supplied ASM 9.6/9.7.1 duplicate, overlay selection, all five ASM artifacts, classifier/extension separation, ambiguity rejection, and generic class-entry collision findings.
- `tests/fabricLibraryResolution.test.ts`: drives the installer path for 1.21.4 and 1.20.4 with Mojang/Fabric ASM metadata, verifies the resulting receipt excludes 9.6 and includes all five 9.7.1 artifacts, and confirms a legacy conflicting receipt is marked partial while the cached 9.6 JAR remains on disk.
- `tests/launchCommandHarness.cpp`: checks native coordinate conflict mediation and scans synthetic ZIP/JAR central directories for duplicate classes, reporting both owners.
- The production native launch builds `-cp` from the resolved receipt and runs the generic classpath JAR scan before `CreateProcessW`.

The regression-generated 1.21.4 Fabric receipt includes only these ASM coordinates:

```
org.ow2.asm:asm:9.7.1
org.ow2.asm:asm-analysis:9.7.1
org.ow2.asm:asm-commons:9.7.1
org.ow2.asm:asm-tree:9.7.1
org.ow2.asm:asm-util:9.7.1
```

The same-class test has no duplicate `ClassReader.class` after mediation. This establishes the expected resolved classpath and test behavior; it is not a scan of the user's Windows installation.

## Verification boundary

Focused tests for Maven mediation and the Fabric install path pass (7 tests), TypeScript type-check passes, and the native harness passes with the Zig host compiler. A Windows x64 PE installer cross-build succeeds. The full unit suite cannot complete in this Linux workspace because no Java executable is installed (the Kotlin-reference test requires Java); an initial `npm ci` also fails because the provided lockfile pins missing `tinyrainbow@1.2.2`, so packages were installed without changing the lockfile for focused testing/building.

This workspace is Linux x86_64 and has no Windows runtime, WebView2, user game installation, or game window. Actual Windows process creation, startup of Fabric Loader, Minecraft 1.21.4 reaching the main menu, and Vanilla 1.21.4 launch are **NOT TESTED** here. The immediate duplicate-class failure is corrected in the resolver and a production pre-launch duplicate check is in place, but successful gameplay must still be confirmed on Windows.
