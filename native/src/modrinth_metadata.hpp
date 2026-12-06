#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include "nlohmann/json.hpp"

namespace vespera::modrinth {
using json = nlohmann::json;

inline const char* json_type_name(const json& value) {
    if (value.is_null()) return "null";
    if (value.is_object()) return "object";
    if (value.is_array()) return "array";
    if (value.is_string()) return "string";
    if (value.is_boolean()) return "boolean";
    if (value.is_number()) return "number";
    return "discarded";
}

struct NullableStringField {
    bool present = false;
    bool isNull = false;
    bool valid = true;
    std::string value;
};

// Modrinth's dependency schema permits either identifier to be absent or explicit
// JSON null. A null ID is semantically absent; non-string, non-null values are invalid.
inline NullableStringField nullable_string_field(
    const json& object, const char* key, bool allowNull, const std::string& path, std::string& error
) {
    NullableStringField result;
    if (!object.is_object()) {
        error = path + " expected object, got " + json_type_name(object);
        result.valid = false;
        return result;
    }
    if (!object.contains(key)) return result;
    result.present = true;
    const json& value = object[key];
    if (value.is_null()) {
        result.isNull = true;
        if (!allowNull) {
            error = path + "." + key + " is null; expected string";
            result.valid = false;
        }
        return result;
    }
    if (!value.is_string()) {
        error = path + "." + key + " has unexpected type " + json_type_name(value) + "; expected string";
        result.valid = false;
        return result;
    }
    result.value = value.get<std::string>();
    return result;
}

struct DependencyFields {
    std::string type;
    std::string projectId;
    std::string versionId;
    std::string projectIdState = "missing";
    std::string versionIdState = "missing";
};

// Validate and decode one entry from a Modrinth version response. This handles the
// actual API shape where project_id or version_id may be explicitly null.
inline bool parse_dependency_fields(
    const json& dependency, size_t index, DependencyFields& fields, std::string& error
) {
    const std::string path = "$.dependencies[" + std::to_string(index) + "]";
    if (!dependency.is_object()) {
        error = path + " expected object, got " + json_type_name(dependency);
        return false;
    }
    auto type = nullable_string_field(dependency, "dependency_type", false, path, error);
    if (!type.valid) return false;
    fields.type = type.present ? type.value : "required";
    if (fields.type != "required" && fields.type != "optional" && fields.type != "incompatible") {
        error = path + ".dependency_type has unexpected value '" + fields.type + "'";
        return false;
    }
    auto projectId = nullable_string_field(dependency, "project_id", true, path, error);
    if (!projectId.valid) return false;
    auto versionId = nullable_string_field(dependency, "version_id", true, path, error);
    if (!versionId.valid) return false;
    fields.projectId = projectId.value;
    fields.versionId = versionId.value;
    fields.projectIdState = !projectId.present ? "missing" : (projectId.isNull ? "null" : (projectId.value.empty() ? "empty" : "string"));
    fields.versionIdState = !versionId.present ? "missing" : (versionId.isNull ? "null" : (versionId.value.empty() ? "empty" : "string"));
    if (fields.type == "required" && fields.projectId.empty() && fields.versionId.empty()) {
        error = path + " has no usable project_id or version_id (both missing/null/empty)";
        return false;
    }
    return true;
}

inline bool validate_project_metadata(const json& project, const std::string& requestedId, std::string& error) {
    if (!project.is_object()) {
        error = "$ expected project object, got " + std::string(json_type_name(project));
        return false;
    }
    auto id = nullable_string_field(project, "id", false, "$", error);
    if (!id.valid) return false;
    auto slug = nullable_string_field(project, "slug", false, "$", error);
    if (!slug.valid) return false;
    auto title = nullable_string_field(project, "title", false, "$", error);
    if (!title.valid) return false;
    if (id.value.empty() || slug.value.empty() || title.value.empty()) {
        error = "$.id, $.slug, and $.title must be non-empty strings";
        return false;
    }
    if (id.value != requestedId && slug.value != requestedId) {
        error = "$.id/$.slug do not identify requested project '" + requestedId + "'";
        return false;
    }
    return true;
}

inline bool validate_version_dependency_array(const json& version, std::string& error) {
    if (!version.is_object()) {
        error = "$ expected version object, got " + std::string(json_type_name(version));
        return false;
    }
    if (!version.contains("dependencies")) return true;
    const json& dependencies = version["dependencies"];
    if (!dependencies.is_array()) {
        error = "$.dependencies has unexpected type " + std::string(json_type_name(dependencies)) + "; expected array";
        return false;
    }
    for (size_t i = 0; i < dependencies.size(); ++i) {
        DependencyFields fields;
        if (!parse_dependency_fields(dependencies[i], i, fields, error)) return false;
    }
    return true;
}

inline bool validate_version_candidate(const json& version, const std::string& expectedProjectId, std::string& error) {
    if (!version.is_object()) {
        error = "$ expected version object, got " + std::string(json_type_name(version));
        return false;
    }
    for (const char* key : {"id", "project_id", "version_number"}) {
        auto field = nullable_string_field(version, key, false, "$", error);
        if (!field.valid) return false;
        if (!field.present || field.value.empty()) {
            error = std::string("$.") + key + " is missing or empty (expected non-empty string)";
            return false;
        }
    }
    if (version["project_id"].get<std::string>() != expectedProjectId) {
        error = "$.project_id does not match requested project '" + expectedProjectId + "'";
        return false;
    }
    if (version.contains("version_type")) {
        auto versionType = nullable_string_field(version, "version_type", false, "$", error);
        if (!versionType.valid) return false;
    }
    for (const char* key : {"game_versions", "loaders", "files"}) {
        if (!version.contains(key)) {
            error = std::string("$.") + key + " is missing (expected array)";
            return false;
        }
        if (!version[key].is_array()) {
            error = std::string("$.") + key + " has unexpected type " + json_type_name(version[key]) + "; expected array";
            return false;
        }
    }
    for (const char* key : {"game_versions", "loaders"}) {
        for (size_t i = 0; i < version[key].size(); ++i) {
            if (!version[key][i].is_string()) {
                error = std::string("$.") + key + "[" + std::to_string(i) + "] has unexpected type " +
                    json_type_name(version[key][i]) + "; expected string";
                return false;
            }
        }
    }
    for (size_t i = 0; i < version["files"].size(); ++i) {
        const auto& file = version["files"][i];
        const std::string filePath = "$.files[" + std::to_string(i) + "]";
        if (!file.is_object()) {
            error = filePath + " expected object, got " + json_type_name(file);
            return false;
        }
        for (const char* key : {"filename", "url"}) {
            auto field = nullable_string_field(file, key, false, filePath, error);
            if (!field.valid) return false;
            if (!field.present || field.value.empty()) {
                error = filePath + "." + key + " is missing or empty (expected non-empty string)";
                return false;
            }
        }
        if (file.contains("primary") && !file["primary"].is_boolean()) {
            error = filePath + ".primary has unexpected type " + json_type_name(file["primary"]) + "; expected boolean";
            return false;
        }
        if (file.contains("size") && (!file["size"].is_number_unsigned() && !file["size"].is_number_integer())) {
            error = filePath + ".size has unexpected type " + json_type_name(file["size"]) + "; expected non-negative integer";
            return false;
        }
        if (file.contains("size") && file["size"].is_number_integer() && !file["size"].is_number_unsigned() &&
            file["size"].get<int64_t>() < 0) {
            error = filePath + ".size is negative; expected non-negative integer";
            return false;
        }
        if (file.contains("hashes")) {
            if (!file["hashes"].is_object()) {
                error = filePath + ".hashes has unexpected type " + json_type_name(file["hashes"]) + "; expected object";
                return false;
            }
            auto sha1 = nullable_string_field(file["hashes"], "sha1", false, filePath + ".hashes", error);
            if (!sha1.valid) return false;
        }
    }
    return validate_version_dependency_array(version, error);
}

} // namespace vespera::modrinth
