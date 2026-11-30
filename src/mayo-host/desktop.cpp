// SPDX-License-Identifier: GPL-3.0-only
// Desktop integration for the Mayonnaise host: file types, default apps and
// revealing documents in the file manager. These are the real host callbacks
// the app uses for Open, Show in Finder and launch actions.

#include "interface.h"

#include "base/desktop_entry.h"
#include "base/mime_apps.h"
#include "base/mime_database.h"
#include "base/url.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>
#include <spawn.h>
#include <sys/wait.h>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace cutefish::reef {
namespace {

constexpr const char* kFileManagerService = "org.freedesktop.FileManager1";
constexpr const char* kFileManagerPath = "/org/freedesktop/FileManager1";

int copyString(const std::string& text, char* buffer, int size) {
    if (buffer && size > 0) {
        const size_t length = std::min(text.size(), static_cast<size_t>(size - 1));
        std::memcpy(buffer, text.data(), length);
        buffer[length] = 0;
    }
    return static_cast<int>(text.size());
}

void spawnDetached(std::vector<std::string> arguments) {
    std::thread([arguments = std::move(arguments)]() mutable {
        std::vector<char*> pointers;
        for (std::string& argument : arguments)
            pointers.push_back(argument.data());
        pointers.push_back(nullptr);
        pid_t process = 0;
        if (posix_spawnp(&process, pointers[0], nullptr, nullptr, pointers.data(), environ) == 0)
            waitpid(process, nullptr, 0);
    }).detach();
}

std::string gvariantString(const std::string& value) {
    std::string result = "'";
    for (const char c : value) {
        if (c == '\\' || c == '\'')
            result += '\\';
        result += c;
    }
    result += '\'';
    return result;
}

}  // namespace

// 84
int hostMimeTypeForFile(const char* path, char* buffer, int size) {
    return copyString(path ? base::mime::typeForFile(path) : std::string(), buffer, size);
}

// 85
int hostMimeIconName(const char* type, int generic, char* buffer, int size) {
    if (!type)
        return copyString(std::string(), buffer, size);
    return copyString(generic ? base::mime::genericIconName(type) : base::mime::iconName(type), buffer, size);
}

// 86
int hostDefaultApplication(const char* type, char* buffer, int size) {
    if (!type)
        return copyString(std::string(), buffer, size);
    return copyString(base::mimeapps::defaultApplication(base::mimeapps::listPaths(), type), buffer, size);
}

// 87
int hostLaunchApplication(const char* path, const char* const* arguments, int count) {
    if (!path)
        return 1;
    std::ifstream file(path);
    std::stringstream contents;
    contents << file.rdbuf();
    std::string id = path;
    const size_t slash = id.rfind('/');
    if (slash != std::string::npos)
        id = id.substr(slash + 1);
    const std::optional<base::DesktopEntry> entry = base::DesktopEntry::parse(id, path, contents.str());
    if (!entry)
        return 1;
    std::vector<std::string> list;
    for (int i = 0; i < count; ++i)
        if (arguments && arguments[i])
            list.emplace_back(arguments[i]);
    std::vector<std::string> command = entry->commandForArguments(list);
    if (command.empty())
        return 1;
    spawnDetached(std::move(command));
    return 0;
}

// 201
int hostShowInFileManager(const char* const* paths, unsigned count, int select) {
    if (!paths || count == 0)
        return 0;
    std::string uris = "[";
    for (unsigned i = 0; i < count; ++i) {
        if (!paths[i] || !*paths[i])
            continue;
        if (uris.size() > 1)
            uris += ", ";
        uris += gvariantString(base::url::fromLocalFile(paths[i]));
    }
    uris += ']';
    spawnDetached(std::vector<std::string>{
        "gdbus", "call", "--session", "--dest", kFileManagerService, "--object-path", kFileManagerPath, "--method",
        std::string(kFileManagerService) + (select ? ".ShowItems" : ".ShowFolders"), uris, ""});
    return 0;
}

}  // namespace cutefish::reef
