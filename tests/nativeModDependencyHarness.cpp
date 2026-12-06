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

    std::cout << "8 native Fabric dependency regression groups passed\n";
    return 0;
}
