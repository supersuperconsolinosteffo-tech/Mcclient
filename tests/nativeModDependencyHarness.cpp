#include "mod_dependency_resolution.hpp"
#include "modrinth_metadata.hpp"
#include "json_state_transaction.hpp"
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

    // 13. Exact Modrinth file-response failure: installMod() used
    // fileObj["hashes"].value(...) when the API field was explicitly null. This
    // reproduces the reported nlohmann type_error.306; validation now rejects it by path.
    json actualProblemResponse = {{"files", json::array({{{"filename", "mod.jar"},
        {"url", "https://cdn.example/mod.jar"}, {"hashes", nullptr}}})}};
    bool reproducedTypeError306 = false;
    try {
        (void)actualProblemResponse["files"][0]["hashes"].value("sha1", "");
    } catch (const json::exception& ex) {
        reproducedTypeError306 = ex.id == 306;
    }
    require(reproducedTypeError306, "fixture did not reproduce the reported nlohmann type_error.306");
    json malformedHashesVersion = {{"id", "v-id"}, {"project_id", "p-id"}, {"version_number", "1.2.3"},
        {"game_versions", json::array({"1.21.4"})}, {"loaders", json::array({"fabric"})},
        {"files", actualProblemResponse["files"]}};
    std::string metadataError;
    require(!vespera::modrinth::validate_version_candidate(malformedHashesVersion, "p-id", metadataError) &&
            metadataError == "$.files[0].hashes has unexpected type null; expected object",
            "null hashes metadata was not rejected with the exact field path");

    // Modrinth dependency identifiers are separately nullable alternate fields.
    json nullableIdDependency = {{"dependency_type", "required"}, {"project_id", "fabric-api"}, {"version_id", nullptr}};
    vespera::modrinth::DependencyFields parsedDependency;
    require(vespera::modrinth::parse_dependency_fields(nullableIdDependency, 0, parsedDependency, metadataError),
            "nullable Modrinth version_id was not interpreted as an absent optional identifier");
    require(parsedDependency.projectId == "fabric-api" && parsedDependency.versionId.empty(),
            "Modrinth dependency ID normalization mismatch");

    // 14. The other alternate-ID form is also valid: project_id null with a pinned version_id.
    json nullableProjectDependency = {{"dependency_type", "required"}, {"project_id", nullptr}, {"version_id", "pinned-version"}};
    require(vespera::modrinth::parse_dependency_fields(nullableProjectDependency, 1, parsedDependency, metadataError),
            "nullable Modrinth project_id was not interpreted as absent");
    require(parsedDependency.projectId.empty() && parsedDependency.versionId == "pinned-version",
            "pinned Modrinth dependency ID normalization mismatch");

    // 15. Missing, explicit-null, and wrong-type required identifiers fail with field paths.
    json missingIds = {{"dependency_type", "required"}};
    require(!vespera::modrinth::parse_dependency_fields(missingIds, 2, parsedDependency, metadataError) &&
            metadataError.find("$.dependencies[2]") != std::string::npos,
            "missing Modrinth dependency identifiers were not diagnosed");
    json nullIds = {{"dependency_type", "required"}, {"project_id", nullptr}, {"version_id", nullptr}};
    require(!vespera::modrinth::parse_dependency_fields(nullIds, 3, parsedDependency, metadataError) &&
            metadataError.find("null") != std::string::npos,
            "both-null Modrinth dependency identifiers were accepted");
    json wrongType = {{"dependency_type", "required"}, {"project_id", 42}, {"version_id", nullptr}};
    require(!vespera::modrinth::parse_dependency_fields(wrongType, 4, parsedDependency, metadataError) &&
            metadataError.find("unexpected type number") != std::string::npos,
            "wrong-type Modrinth dependency identifier was not diagnosed");

    // 16. Candidate response validation handles missing/null/type errors before any value() access.
    json validVersion = {{"id", "v-id"}, {"project_id", "p-id"}, {"version_number", "1.2.3"},
        {"game_versions", json::array({"1.21.4"})}, {"loaders", json::array({"fabric"})},
        {"files", json::array({{{"filename", "mod.jar"}, {"url", "https://cdn.example/mod.jar"},
                                {"hashes", {{"sha1", std::string(40, 'a')}}}, {"primary", true}}})},
        {"dependencies", json::array({nullableIdDependency})}};
    require(vespera::modrinth::validate_version_candidate(validVersion, "p-id", metadataError),
            "valid Modrinth version metadata was rejected");
    json missingProperty = validVersion;
    missingProperty.erase("version_number");
    require(!vespera::modrinth::validate_version_candidate(missingProperty, "p-id", metadataError) &&
            metadataError.find("$.version_number") != std::string::npos,
            "missing version_number did not report its field path");
    json nullProperty = validVersion;
    nullProperty["project_id"] = nullptr;
    require(!vespera::modrinth::validate_version_candidate(nullProperty, "p-id", metadataError) &&
            metadataError.find("$.project_id is null") != std::string::npos,
            "explicit null project_id did not report its field path");
    json wrongPropertyType = validVersion;
    wrongPropertyType["project_id"] = json::array();
    require(!vespera::modrinth::validate_version_candidate(wrongPropertyType, "p-id", metadataError) &&
            metadataError.find("unexpected type array") != std::string::npos,
            "unexpected project_id type was not diagnosed");
    json badDependencyMetadata = validVersion;
    badDependencyMetadata["dependencies"][0]["version_id"] = nullptr;
    badDependencyMetadata["dependencies"][0]["project_id"] = nullptr;
    require(!vespera::modrinth::validate_version_candidate(badDependencyMetadata, "p-id", metadataError) &&
            metadataError.find("$.dependencies[0]") != std::string::npos,
            "malformed dependency metadata was not rejected with its path");

    // 17. Failed dependency resolution rolls back profile/installed-state registration;
    // a committed operation keeps its complete state change.
    json transactionalState = {{"installedMods", json::array()}, {"profile", {{"enabledModIds", json::array()}}}};
    {
        vespera::JsonStateTransaction transaction(transactionalState);
        transactionalState["installedMods"].push_back({{"id", "child-dependency"}});
        transactionalState["profile"]["enabledModIds"].push_back("child-dependency");
    }
    require(transactionalState["installedMods"].empty() && transactionalState["profile"]["enabledModIds"].empty(),
            "failed dependency task left partial installed/profile state");
    {
        vespera::JsonStateTransaction transaction(transactionalState);
        transactionalState["installedMods"].push_back({{"id", "complete-dependency"}});
        transactionalState["profile"]["enabledModIds"].push_back("complete-dependency");
        transaction.commit();
    }
    require(transactionalState["installedMods"].size() == 1 &&
            transactionalState["profile"]["enabledModIds"][0] == "complete-dependency",
            "successful dependency commit was rolled back");

    std::cout << "17 native Fabric dependency regression groups passed\n";
    return 0;
}
