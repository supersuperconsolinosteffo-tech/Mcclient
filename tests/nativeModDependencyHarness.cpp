#include "mod_dependency_resolution.hpp"
#include <iostream>
#include <map>
#include <string>

using vespera::mods::DependencyKind;
using vespera::mods::inspect_fabric_dependencies;
using vespera::mods::version_satisfies;
using json = nlohmann::json;

static void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}

int main() {
    const json root = {
        {"id", "vespera-client"}, {"version", "1.2.2"},
        {"depends", {{"minecraft", "1.21.4"}, {"fabricloader", ">=0.16.0"},
                     {"fabric-api", "*"}, {"fabric-language-kotlin", ">=1.11.0"}}},
        {"recommends", {{"modmenu", "*"}}}
    };
    const std::map<std::string, std::string> runtime = {
        {"minecraft", "1.21.4"}, {"fabricloader", "0.16.10"}
    };

    // 1. Missing required dependencies are explicitly reported.
    auto missing = inspect_fabric_dependencies(root, runtime);
    require(missing.missingRequired.size() == 2, "required missing dependencies were not reported");
    require(missing.missingRequired[0].id == "fabric-api", "first required dependency id mismatch");
    require(missing.missingRequired[1].id == "fabric-language-kotlin", "second required dependency id mismatch");

    // 2. Compatible selected versions satisfy Fabric's manifest ranges, including build metadata.
    auto compatibleVersions = runtime;
    compatibleVersions["fabric-api"] = "0.114.0+1.21.4";
    compatibleVersions["fabric-language-kotlin"] = "1.13.0+kotlin.2.1.0";
    auto compatible = inspect_fabric_dependencies(root, compatibleVersions);
    require(compatible.missingRequired.empty() && compatible.incompatible.empty(), "compatible dependencies were rejected");

    // 3. Optional dependencies are surfaced without becoming launch blockers.
    require(compatible.optional.size() == 1 && compatible.optional[0].id == "modmenu" &&
            compatible.optional[0].kind == DependencyKind::optional, "optional dependency reporting mismatch");
    require(compatible.missingRequired.empty(), "missing optional dependency blocked launch");

    // 4. An installed required dependency below its declared minimum is incompatible.
    auto tooOld = compatibleVersions;
    tooOld["fabric-language-kotlin"] = "1.10.0";
    auto incompatible = inspect_fabric_dependencies(root, tooOld);
    require(incompatible.incompatible.size() == 1 && incompatible.incompatible[0].id == "fabric-language-kotlin",
            "too-old required dependency was not rejected");

    // 5. Fabric's incompatible/breaks sections identify an installed conflict.
    json conflictManifest = {{"id", "sample"}, {"breaks", {{"badmod", "<2.0.0"}}},
                             {"conflicts", {{"otherbadmod", "*"}}}};
    auto conflicts = inspect_fabric_dependencies(conflictManifest, {{"badmod", "1.9.9"}, {"otherbadmod", "1.0"}});
    require(conflicts.incompatible.size() == 2, "Fabric breaks/conflicts entries were not reported");

    // 6. Already installed compatible dependencies are recognized as complete and need no fetch.
    const auto alreadyInstalled = inspect_fabric_dependencies(root, compatibleVersions);
    require(alreadyInstalled.missingRequired.empty(), "already-installed dependencies were considered missing");

    // 7. Transitive dependency manifests are independently resolvable by the same generic checker.
    json transitive = {{"id", "fabric-api"}, {"depends", {{"fabric-language-kotlin", ">=1.11.0"}}}};
    auto transitiveReport = inspect_fabric_dependencies(transitive, {{"fabric-language-kotlin", "1.13.0+kotlin.2.1.0"}});
    require(transitiveReport.missingRequired.empty() && transitiveReport.incompatible.empty(), "transitive requirement failed resolution");
    auto transitiveMissing = inspect_fabric_dependencies(transitive, {});
    require(transitiveMissing.missingRequired.size() == 1, "transitive missing requirement was not discovered");

    // 8. Comparator conjunctions, alternatives, exact versions, and wildcard ranges work.
    require(version_satisfies("1.13.0+kotlin.2.1.0", ">=1.11.0 <2.0.0"), "comparator range failed");
    require(version_satisfies("1.13.0", "<1.11.0 || >=1.13.0"), "OR range failed");
    require(version_satisfies("0.114.0+1.21.4", "0.114.0"), "exact version with build metadata failed");
    require(version_satisfies("anything", "*"), "wildcard range failed");
    require(version_satisfies("0.16.10", "<=0.16.10"), "maximum inclusive range failed");
    require(version_satisfies("0.16.10", "=0.16.10"), "explicit exact range failed");
    require(!version_satisfies("0.16.10", ">=0.19.5"), "loader minimum comparison incorrectly accepted 0.16.10");

    // 9. Exact reported regression: the newest 1.21.4 Fabric Language Kotlin
    // candidate requires Loader >=0.19.5 and must not pass Loader 0.16.10.
    const std::map<std::string, std::string> loader016 = {
        {"minecraft", "1.21.4"}, {"fabricloader", "0.16.10"}, {"java", "21"}
    };
    json tooNewKotlin = {{"id", "fabric-language-kotlin"}, {"version", "1.13.10+kotlin.2.2.20"},
                         {"depends", {{"minecraft", "1.21.4"}, {"fabricloader", ">=0.19.5"}}}};
    require(!vespera::mods::fabric_runtime_compatible(tooNewKotlin, loader016),
            "Fabric Language Kotlin requiring Loader >=0.19.5 passed Loader 0.16.10");

    // 10. Candidate ordering falls back to the newest genuinely compatible stable JAR.
    json candidates = json::array({
        {{"id", "kotlin-new"}, {"version_number", "1.13.10+kotlin.2.2.20"}, {"version_type", "release"},
         {"game_versions", json::array({"1.21.4"})}, {"loaders", json::array({"fabric"})}},
        {{"id", "kotlin-compatible"}, {"version_number", "1.11.0+kotlin.2.0.0"}, {"version_type", "release"},
         {"game_versions", json::array({"1.21.4"})}, {"loaders", json::array({"fabric"})}},
        {{"id", "wrong-mc"}, {"version_number", "9.0.0"}, {"version_type", "release"},
         {"game_versions", json::array({"1.21.1"})}, {"loaders", json::array({"fabric"})}}
    });
    const size_t chosen = vespera::mods::select_compatible_modrinth_candidate(
        candidates, "1.21.4", ">=1.11.0", [&](const json& candidate) {
            if (candidate.value("id", "") == "kotlin-new") return vespera::mods::fabric_runtime_compatible(tooNewKotlin, loader016);
            json older = {{"id", "fabric-language-kotlin"}, {"version", "1.11.0+kotlin.2.0.0"},
                          {"depends", {{"minecraft", "1.21.4"}, {"fabricloader", ">=0.16.0 <0.19.0"}}}};
            return vespera::mods::fabric_runtime_compatible(older, loader016);
        });
    require(chosen == 1, "compatible Kotlin release was not selected after rejecting the newer incompatible release");

    // 11. If every exact-Minecraft candidate has an incompatible manifest, selection safely fails.
    const size_t none = vespera::mods::select_compatible_modrinth_candidate(
        json::array({candidates[0]}), "1.21.4", ">=1.11.0", [&](const json&) {
            return vespera::mods::fabric_runtime_compatible(tooNewKotlin, loader016);
        });
    require(none == std::numeric_limits<size_t>::max(), "no-compatible-release case did not fail closed");

    // 12. The same runtime gate applies recursively, and incompatible artifacts are never registered.
    json transitiveBad = {{"id", "some-required-library"}, {"version", "2.0.0"},
                          {"depends", {{"fabricloader", ">=0.19.5"}}}};
    json parent = {{"id", "fabric-api"}, {"version", "0.114.0+1.21.4"},
                   {"depends", {{"minecraft", "1.21.4"}, {"some-required-library", ">=1.0.0"}}}};
    require(vespera::mods::fabric_runtime_compatible(parent, loader016), "compatible parent rejected before transitive check");
    require(!vespera::mods::fabric_runtime_compatible(transitiveBad, loader016), "transitive Loader incompatibility was missed");
    std::vector<std::string> installedRecords;
    if (vespera::mods::can_register_fabric_mod(tooNewKotlin, loader016)) installedRecords.push_back("fabric-language-kotlin");
    require(installedRecords.empty(), "incompatible dependency was marked successfully installed");

    std::cout << "12 native Fabric dependency regression groups passed\n";
    return 0;
}
