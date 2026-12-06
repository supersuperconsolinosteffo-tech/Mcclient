#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace vespera::mods {
using json = nlohmann::json;

enum class DependencyKind { required, optional, incompatible };

struct DependencyRequirement {
    std::string id;
    std::string range;
    DependencyKind kind = DependencyKind::required;
};

struct DependencyProblem {
    std::string id;
    std::string expected;
    std::string actual;
};

struct DependencyReport {
    std::vector<DependencyRequirement> required;
    std::vector<DependencyRequirement> optional;
    std::vector<DependencyProblem> missingRequired;
    std::vector<DependencyProblem> incompatible;
};

inline std::vector<uint32_t> numeric_version_parts(std::string version) {
    const size_t build = version.find('+');
    if (build != std::string::npos) version.resize(build);
    while (!version.empty() && (version.front() == 'v' || version.front() == 'V')) version.erase(version.begin());
    std::vector<uint32_t> parts;
    size_t cursor = 0;
    while (cursor < version.size()) {
        while (cursor < version.size() && !std::isdigit(static_cast<unsigned char>(version[cursor]))) ++cursor;
        if (cursor == version.size()) break;
        uint64_t value = 0;
        while (cursor < version.size() && std::isdigit(static_cast<unsigned char>(version[cursor]))) {
            value = std::min<uint64_t>(UINT32_MAX, value * 10 + static_cast<unsigned>(version[cursor++] - '0'));
        }
        parts.push_back(static_cast<uint32_t>(value));
    }
    return parts;
}

inline int compare_versions(const std::string& left, const std::string& right) {
    const auto a = numeric_version_parts(left);
    const auto b = numeric_version_parts(right);
    const size_t count = std::max(a.size(), b.size());
    for (size_t i = 0; i < count; ++i) {
        const uint32_t av = i < a.size() ? a[i] : 0;
        const uint32_t bv = i < b.size() ? b[i] : 0;
        if (av < bv) return -1;
        if (av > bv) return 1;
    }
    return 0;
}

inline bool one_version_clause_satisfied(const std::string& actual, std::string clause) {
    while (!clause.empty() && std::isspace(static_cast<unsigned char>(clause.front()))) clause.erase(clause.begin());
    while (!clause.empty() && std::isspace(static_cast<unsigned char>(clause.back()))) clause.pop_back();
    if (clause.empty() || clause == "*") return true;

    std::string op;
    for (const char* candidate : {">=", "<=", "!=", ">", "<", "="}) {
        const size_t length = std::char_traits<char>::length(candidate);
        if (clause.compare(0, length, candidate) == 0) {
            op = candidate;
            clause.erase(0, length);
            break;
        }
    }
    while (!clause.empty() && std::isspace(static_cast<unsigned char>(clause.front()))) clause.erase(clause.begin());
    if (clause.empty()) return false;
    const int cmp = compare_versions(actual, clause);
    if (op == ">=") return cmp >= 0;
    if (op == ">") return cmp > 0;
    if (op == "<=") return cmp <= 0;
    if (op == "<") return cmp < 0;
    if (op == "!=") return cmp != 0;
    return cmp == 0;
}

// Fabric metadata commonly uses exact versions, '*', and comparator lists such as '>=1.11.0 <2.0.0'.
inline bool version_satisfies(const std::string& actual, const std::string& range) {
    if (range.empty() || range == "*") return true;
    size_t orStart = 0;
    while (orStart <= range.size()) {
        size_t orEnd = range.find("||", orStart);
        if (orEnd == std::string::npos) orEnd = range.size();
        const std::string alternative = range.substr(orStart, orEnd - orStart);
        bool all = true;
        size_t cursor = 0;
        while (cursor < alternative.size()) {
            while (cursor < alternative.size() && (std::isspace(static_cast<unsigned char>(alternative[cursor])) || alternative[cursor] == ',')) ++cursor;
            if (cursor >= alternative.size()) break;
            size_t end = cursor;
            if (alternative.compare(cursor, 2, ">=") == 0 || alternative.compare(cursor, 2, "<=") == 0 || alternative.compare(cursor, 2, "!=") == 0) end += 2;
            else if (alternative[cursor] == '>' || alternative[cursor] == '<' || alternative[cursor] == '=') ++end;
            while (end < alternative.size() && !std::isspace(static_cast<unsigned char>(alternative[end])) && alternative[end] != ',') ++end;
            if (!one_version_clause_satisfied(actual, alternative.substr(cursor, end - cursor))) { all = false; break; }
            cursor = end;
        }
        if (all) return true;
        if (orEnd == range.size()) break;
        orStart = orEnd + 2;
    }
    return false;
}

inline std::vector<DependencyRequirement> read_dependency_section(const json& manifest, const char* key, DependencyKind kind) {
    std::vector<DependencyRequirement> out;
    if (!manifest.contains(key) || !manifest[key].is_object()) return out;
    for (auto it = manifest[key].begin(); it != manifest[key].end(); ++it) {
        std::string range;
        if (it.value().is_string()) range = it.value().get<std::string>();
        else if (it.value().is_array()) {
            // Fabric permits a version-predicate array; preserve each term as an AND expression.
            for (const auto& predicate : it.value()) {
                if (!predicate.is_string()) { range.clear(); break; }
                if (!range.empty()) range += ' ';
                range += predicate.get<std::string>();
            }
        } else continue;
        out.push_back({it.key(), range.empty() ? "*" : range, kind});
    }
    return out;
}

inline DependencyReport inspect_fabric_dependencies(
    const json& manifest,
    const std::map<std::string, std::string>& installedModVersions
) {
    DependencyReport report;
    auto required = read_dependency_section(manifest, "depends", DependencyKind::required);
    auto recommends = read_dependency_section(manifest, "recommends", DependencyKind::optional);
    auto suggests = read_dependency_section(manifest, "suggests", DependencyKind::optional);
    auto breaks = read_dependency_section(manifest, "breaks", DependencyKind::incompatible);
    auto conflicts = read_dependency_section(manifest, "conflicts", DependencyKind::incompatible);
    report.required = required;
    report.optional = recommends;
    report.optional.insert(report.optional.end(), suggests.begin(), suggests.end());

    for (const auto& dependency : required) {
        const auto found = installedModVersions.find(dependency.id);
        if (found == installedModVersions.end()) {
            report.missingRequired.push_back({dependency.id, dependency.range, ""});
        } else if (!version_satisfies(found->second, dependency.range)) {
            report.incompatible.push_back({dependency.id, dependency.range, found->second});
        }
    }
    breaks.insert(breaks.end(), conflicts.begin(), conflicts.end());
    for (const auto& dependency : breaks) {
        const auto found = installedModVersions.find(dependency.id);
        if (found != installedModVersions.end() && version_satisfies(found->second, dependency.range)) {
            report.incompatible.push_back({dependency.id, "must not match " + dependency.range, found->second});
        }
    }
    return report;
}

} // namespace vespera::mods
