#include "launch_command.hpp"
#include "launch_diagnostics.hpp"
#include "maven_dependency_resolution.hpp"
#include "native_zip.hpp"
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
void put16(std::vector<uint8_t>& out, uint16_t value) {
    out.push_back(static_cast<uint8_t>(value)); out.push_back(static_cast<uint8_t>(value >> 8));
}
void put32(std::vector<uint8_t>& out, uint32_t value) {
    put16(out, static_cast<uint16_t>(value)); put16(out, static_cast<uint16_t>(value >> 16));
}
void writeJar(const std::filesystem::path& path, const std::vector<std::string>& entries) {
    std::vector<uint8_t> bytes, central;
    for (const auto& name : entries) {
        const uint32_t offset = static_cast<uint32_t>(bytes.size());
        put32(bytes, 0x04034b50); put16(bytes, 20); put16(bytes, 0); put16(bytes, 0);
        put16(bytes, 0); put16(bytes, 0); put32(bytes, 0); put32(bytes, 0); put32(bytes, 0);
        put16(bytes, static_cast<uint16_t>(name.size())); put16(bytes, 0);
        bytes.insert(bytes.end(), name.begin(), name.end());

        put32(central, 0x02014b50); put16(central, 20); put16(central, 20);
        put16(central, 0); put16(central, 0); put16(central, 0); put16(central, 0);
        put32(central, 0); put32(central, 0); put32(central, 0);
        put16(central, static_cast<uint16_t>(name.size())); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0); put32(central, 0); put32(central, offset);
        central.insert(central.end(), name.begin(), name.end());
    }
    const uint32_t centralOffset = static_cast<uint32_t>(bytes.size());
    bytes.insert(bytes.end(), central.begin(), central.end());
    put32(bytes, 0x06054b50); put16(bytes, 0); put16(bytes, 0);
    put16(bytes, static_cast<uint16_t>(entries.size())); put16(bytes, static_cast<uint16_t>(entries.size()));
    put32(bytes, static_cast<uint32_t>(central.size())); put32(bytes, centralOffset); put16(bytes, 0);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
}

int main() {
    using vespera::build_windows_command_line;
    using vespera::quote_windows_argument;

    assert(quote_windows_argument(L"plain") == L"\"plain\"");
    assert(quote_windows_argument(L"space here") == L"\"space here\"");
    assert(quote_windows_argument(L"quote\"inside") == L"\"quote\\\"inside\"");
    assert(quote_windows_argument(L"ends\\\\") == L"\"ends\\\\\\\\\"");
    assert(quote_windows_argument(L"C:\\Users\\Zoë\\Saved Games\\Minecraft & #1") ==
           L"\"C:\\Users\\Zoë\\Saved Games\\Minecraft & #1\"");
    assert(quote_windows_argument(L"unicode 雪 and quote \" plus trailing\\\\") ==
           L"\"unicode 雪 and quote \\\" plus trailing\\\\\\\\\"");

    const std::wstring command = build_windows_command_line(
        L"C:\\Program Files\\Java\\bin\\javaw.exe",
        {L"-Dgreeting=hello world", L"arg with \"quote\"", L"trailing\\"});
    assert(command == L"\"C:\\Program Files\\Java\\bin\\javaw.exe\" "
                      L"\"-Dgreeting=hello world\" "
                      L"\"arg with \\\"quote\\\"\" "
                      L"\"trailing\\\\\"");

    const std::string crashText = "[INFO] Starting client\njava.lang.RuntimeException: startup failed\nCaused by: java.lang.UnsatisfiedLinkError: missing native";
    assert(vespera::first_meaningful_exception(crashText) == "java.lang.RuntimeException: startup failed");
    assert(vespera::first_meaningful_exception("normal startup output\nWindow created").empty());
    assert(vespera::first_meaningful_exception("Could not find or load main class net.fabricmc.loader.impl.launch.knot.Client") ==
           "Could not find or load main class net.fabricmc.loader.impl.launch.knot.Client");
    assert(vespera::first_meaningful_exception("Mixin apply failed for mod example") ==
           "Mixin apply failed for mod example");

    const auto resolvedAsm = vespera::resolve_maven_dependencies({
        {"org.ow2.asm:asm:9.6", "Mojang"},
        {"org.ow2.asm:asm:9.7.1", "Fabric Loader"},
        {"org.ow2.asm:asm-analysis:9.7.1", "Fabric Loader"},
        {"org.ow2.asm:asm-commons:9.7.1", "Fabric Loader"},
        {"org.ow2.asm:asm-tree:9.7.1", "Fabric Loader"},
        {"org.ow2.asm:asm-util:9.7.1", "Fabric Loader"},
    });
    assert(resolvedAsm.selectedIndices.size() == 5);
    assert(resolvedAsm.selectedIndices[0] == 1);
    assert(resolvedAsm.selectedIndices[1] == 2);
    assert(resolvedAsm.selectedIndices[2] == 3);
    assert(resolvedAsm.selectedIndices[3] == 4);
    assert(resolvedAsm.selectedIndices[4] == 5);
    assert(resolvedAsm.replacementMessages.size() == 1);
    const auto nativeClassifiers = vespera::resolve_maven_dependencies({
        {"org.example:tool:1.0:linux-x64", "Mojang"},
        {"org.example:tool:1.0:windows-x64", "Mojang"},
    });
    assert(nativeClassifiers.selectedIndices.size() == 2);
    bool ambiguous = false;
    try {
        vespera::resolve_maven_dependencies({
            {"org.example:lib:1.0", "Fabric Loader"},
            {"org.example:lib:2.0", "Fabric Loader"},
        });
    } catch (const std::runtime_error&) { ambiguous = true; }
    assert(ambiguous);

    const auto tempRoot = std::filesystem::temp_directory_path() / "vespera-duplicate-class-harness";
    std::filesystem::create_directories(tempRoot);
    const auto asm96 = tempRoot / "asm-9.6.jar";
    const auto asm971 = tempRoot / "asm-9.7.1.jar";
    writeJar(asm96, {"org/objectweb/asm/ClassReader.class", "org/objectweb/asm/ClassVisitor.class"});
    writeJar(asm971, {"org/objectweb/asm/ClassReader.class"});
    const auto duplicateClasses = vespera::native_zip::find_duplicate_classes({asm96, asm971});
    assert(duplicateClasses.size() == 1);
    assert(duplicateClasses[0].classEntry == "org/objectweb/asm/ClassReader.class");
    assert(duplicateClasses[0].firstJar == asm96 && duplicateClasses[0].secondJar == asm971);

    const auto jacksonCore = tempRoot / "jackson-core.jar";
    const auto jacksonDatabind = tempRoot / "jackson-databind.jar";
    writeJar(jacksonCore, {"module-info.class", "com/fasterxml/jackson/core/JsonFactory.class",
                           "META-INF/versions/9/module-info.class"});
    writeJar(jacksonDatabind, {"module-info.class", "com/fasterxml/jackson/databind/ObjectMapper.class",
                               "META-INF/versions/17/module-info.class"});
    assert(vespera::native_zip::find_duplicate_classes({jacksonCore, jacksonDatabind}).empty());

    const auto mrA = tempRoot / "mr-a.jar";
    const auto mrB = tempRoot / "mr-b.jar";
    writeJar(mrA, {"META-INF/versions/9/module-info.class",
                   "META-INF/versions/9/com/example/Versioned.class",
                   "META-INF/versions/21/com/example/Versioned.class",
                   "META-INF/versions/8/com/example/Unsupported.class"});
    writeJar(mrB, {"META-INF/versions/17/module-info.class",
                   "META-INF/versions/17/com/example/Versioned.class"});
    const auto mrDuplicates = vespera::native_zip::find_duplicate_classes({mrA, mrB});
    assert(mrDuplicates.size() == 1);
    assert(mrDuplicates[0].classEntry == "com/example/Versioned.class");
    assert(mrDuplicates[0].firstJar == mrA && mrDuplicates[0].secondJar == mrB);

    const auto runtimeA = tempRoot / "runtime-a.jar";
    const auto runtimeB = tempRoot / "runtime-b.jar";
    writeJar(runtimeA, {"com/example/ActualRuntimeClass.class"});
    writeJar(runtimeB, {"com/example/ActualRuntimeClass.class"});
    const auto realDuplicates = vespera::native_zip::find_duplicate_classes({runtimeA, runtimeB});
    assert(realDuplicates.size() == 1);
    assert(realDuplicates[0].classEntry == "com/example/ActualRuntimeClass.class");
    assert(realDuplicates[0].firstJar == runtimeA && realDuplicates[0].secondJar == runtimeB);

    std::filesystem::remove_all(tempRoot);
    return 0;
}
