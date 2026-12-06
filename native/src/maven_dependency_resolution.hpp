#pragma once

#include <algorithm>
#include <cctype>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace vespera {

struct MavenDependencyRef {
    std::string coordinate;
    std::string source;
};

struct MavenDependencyResolution {
    std::vector<size_t> selectedIndices;
    std::vector<std::string> replacementMessages;
};

struct MavenIdentity {
    std::string key;
    std::string version;
};

inline bool parse_maven_identity(const std::string& coordinate, MavenIdentity& result) {
    const size_t at = coordinate.find('@');
    if (at != std::string::npos && coordinate.find('@', at + 1) != std::string::npos) return false;
    const std::string gavc = coordinate.substr(0, at);
    const std::string extension = at == std::string::npos ? "jar" : coordinate.substr(at + 1);
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= gavc.size()) {
        const size_t end = gavc.find(':', start);
        parts.push_back(gavc.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    if ((parts.size() != 3 && parts.size() != 4) || extension.empty()) return false;
    auto valid = [](const std::string& value, bool group = false) {
        if (value.empty()) return false;
        return std::all_of(value.begin(), value.end(), [group](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == '-' || c == '+' || c == '~' || c == '.' || (group && c == '.');
        });
    };
    if (!valid(parts[0], true) || !valid(parts[1]) || !valid(parts[2]) ||
        (parts.size() == 4 && !valid(parts[3])) || !valid(extension)) return false;
    result.version = parts[2];
    result.key = parts[0] + ":" + parts[1] + ":" + (parts.size() == 4 ? parts[3] : "") + "@" + extension;
    return true;
}

/**
 * Resolves inherited Maven dependencies with the loader profile as an overlay.
 * Coordinates are compared by group, artifact, classifier and extension, then
 * selected using source precedence (Mojang base < Fabric Loader profile).
 */
inline MavenDependencyResolution resolve_maven_dependencies(
    const std::vector<MavenDependencyRef>& entries,
    const std::map<std::string, int>& sourcePriority = {{"Mojang", 0}, {"Fabric Loader", 1}}) {
    MavenDependencyResolution result;
    std::map<std::string, size_t> selectedByKey;
    auto priority = [&](const std::string& source) {
        const auto found = sourcePriority.find(source);
        return found == sourcePriority.end() ? 0 : found->second;
    };
    for (size_t i = 0; i < entries.size(); ++i) {
        MavenIdentity identity;
        if (!parse_maven_identity(entries[i].coordinate, identity)) {
            throw std::runtime_error("Invalid Maven dependency coordinate " + entries[i].coordinate + " from " + entries[i].source + ".");
        }
        const auto found = selectedByKey.find(identity.key);
        if (found == selectedByKey.end()) {
            selectedByKey.emplace(identity.key, result.selectedIndices.size());
            result.selectedIndices.push_back(i);
            continue;
        }
        const size_t selectedPosition = found->second;
        const size_t selectedIndex = result.selectedIndices[selectedPosition];
        MavenIdentity selectedIdentity;
        parse_maven_identity(entries[selectedIndex].coordinate, selectedIdentity);
        const auto& selected = entries[selectedIndex];
        const auto& candidate = entries[i];
        if (identity.version == selectedIdentity.version) {
            if (selected.source == candidate.source) continue;
            if (priority(candidate.source) > priority(selected.source)) {
                result.replacementMessages.push_back(selected.coordinate + " (" + selected.source + ") -> " + candidate.coordinate + " (" + candidate.source + ")");
                result.selectedIndices[selectedPosition] = i;
            } else if (priority(candidate.source) == priority(selected.source)) {
                throw std::runtime_error("Conflicting Maven metadata sources for " + identity.key + " from " + selected.source + " and " + candidate.source + ".");
            }
            continue;
        }
        if (selected.source == candidate.source) {
            throw std::runtime_error("Ambiguous Maven dependency metadata: " + selected.coordinate + " and " + candidate.coordinate + " are both declared by " + candidate.source + ".");
        }
        if (priority(candidate.source) == priority(selected.source)) {
            throw std::runtime_error("Conflicting Maven dependency versions for " + identity.key + ": " + selected.coordinate + " (" + selected.source + ") vs " + candidate.coordinate + " (" + candidate.source + ").");
        }
        if (priority(candidate.source) > priority(selected.source)) {
            result.replacementMessages.push_back(selected.coordinate + " (" + selected.source + ") -> " + candidate.coordinate + " (" + candidate.source + ")");
            result.selectedIndices[selectedPosition] = i;
        }
    }
    std::sort(result.selectedIndices.begin(), result.selectedIndices.end());
    return result;
}

} // namespace vespera
