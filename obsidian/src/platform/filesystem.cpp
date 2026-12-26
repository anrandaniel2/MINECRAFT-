#include "obsidian/platform/filesystem.hpp"

#if defined(__ANDROID__)
#include "obsidian/platform/android.hpp"
#endif

#include <algorithm>
#include <cstdlib>
#include <fstream>

#include <filesystem>

#include "obsidian/platform/platform.hpp"

namespace obsidian::platform {
namespace fs = std::filesystem;
namespace {

#if !defined(__ANDROID__)
std::string environment(std::string_view name) {
    const char* value = std::getenv(std::string(name).c_str());
    return value == nullptr ? std::string() : std::string(value);
}

// Only the desktop path layout reads the environment; Android gets its directories from the
// activity that started the engine.
std::string home_directory() {
    std::string home = environment("HOME");
    if (home.empty()) {
        home = environment("USERPROFILE");
    }
    return home;
}
#endif

}  // namespace

bool file_exists(std::string_view path) {
    std::error_code error;
    return fs::is_regular_file(fs::path(path), error);
}

bool directory_exists(std::string_view path) {
    std::error_code error;
    return fs::is_directory(fs::path(path), error);
}

base::Result<std::string> read_text_file(std::string_view path) {
    std::ifstream stream(fs::path(path), std::ios::binary);
    if (!stream) {
        return base::Result<std::string>{base::ErrorCode::NotFound,
                                         "cannot open " + std::string(path)};
    }
    std::string contents((std::istreambuf_iterator<char>(stream)),
                         std::istreambuf_iterator<char>());
    return contents;
}

base::Result<std::vector<std::uint8_t>> read_binary_file(std::string_view path) {
    std::ifstream stream(fs::path(path), std::ios::binary);
    if (!stream) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::NotFound,
                                                       "cannot open " + std::string(path)};
    }
    stream.seekg(0, std::ios::end);
    const auto size = stream.tellg();
    if (size < 0) {
        return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::IoFailure,
                                                      "cannot size " + std::string(path)};
    }
    stream.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!bytes.empty()) {
        stream.read(reinterpret_cast<char*>(bytes.data()), size);
        if (!stream) {
            return base::Result<std::vector<std::uint8_t>>{base::ErrorCode::IoFailure,
                                                           "short read on " + std::string(path)};
        }
    }
    return bytes;
}

base::Status write_text_file(std::string_view path, std::string_view contents) {
    std::ofstream stream(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!stream) {
        return base::Status{base::ErrorCode::IoFailure, "cannot write " + std::string(path)};
    }
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!stream) {
        return base::Status{base::ErrorCode::IoFailure, "short write on " + std::string(path)};
    }
    return base::Status{};
}

base::Status write_binary_file(std::string_view path, const std::uint8_t* data,
                               std::size_t size) {
    std::ofstream stream(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!stream) {
        return base::Status{base::ErrorCode::IoFailure, "cannot write " + std::string(path)};
    }
    if (size > 0) {
        stream.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    }
    if (!stream) {
        return base::Status{base::ErrorCode::IoFailure, "short write on " + std::string(path)};
    }
    return base::Status{};
}

base::Status create_directories(std::string_view path) {
    std::error_code error;
    fs::create_directories(fs::path(path), error);
    if (error) {
        return base::Status{base::ErrorCode::IoFailure,
                            "cannot create " + std::string(path) + ": " + error.message()};
    }
    return base::Status{};
}

base::Result<std::vector<std::string>> list_directory(std::string_view path) {
    std::error_code error;
    std::vector<std::string> names;
    if (!fs::is_directory(fs::path(path), error)) {
        return base::Result<std::vector<std::string>>{base::ErrorCode::NotFound,
                                                     "not a directory: " + std::string(path)};
    }
    for (fs::directory_iterator iterator(fs::path(path), error), end; iterator != end;
         iterator.increment(error)) {
        if (error) {
            return base::Result<std::vector<std::string>>{
                base::ErrorCode::IoFailure,
                "cannot list " + std::string(path) + ": " + error.message()};
        }
        names.push_back(iterator->path().filename().string());
    }
    std::sort(names.begin(), names.end());
    return names;
}

base::Result<std::vector<std::string>> find_files(std::string_view root,
                                                  std::string_view extension) {
    std::error_code error;
    std::vector<std::string> files;
    if (!fs::is_directory(fs::path(root), error)) {
        return base::Result<std::vector<std::string>>{base::ErrorCode::NotFound,
                                                     "not a directory: " + std::string(root)};
    }
    for (fs::recursive_directory_iterator iterator(fs::path(root), error), end; iterator != end;
         iterator.increment(error)) {
        if (error) {
            return base::Result<std::vector<std::string>>{
                base::ErrorCode::IoFailure,
                "cannot walk " + std::string(root) + ": " + error.message()};
        }
        if (!iterator->is_regular_file(error)) {
            continue;
        }
        const std::string path = iterator->path().string();
        if (extension.empty() ||
            (path.size() >= extension.size() &&
             path.compare(path.size() - extension.size(), extension.size(), extension) == 0)) {
            files.push_back(path);
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string join_path(std::string_view left, std::string_view right) {
    if (left.empty()) {
        return std::string(right);
    }
    if (right.empty()) {
        return std::string(left);
    }
    std::string result(left);
    if (result.back() != '/' && result.back() != '\\') {
        result.push_back('/');
    }
    result.append(right);
    return result;
}

std::string file_name(std::string_view path) {
    const std::size_t slash = path.find_last_of("/\\");
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

std::string extension_of(std::string_view path) {
    const std::string name = file_name(path);
    const std::size_t dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string() : name.substr(dot);
}

Paths Paths::resolve() {
    Paths paths;
#if defined(__ANDROID__)
    // The launcher activity unpacks the shipped resources into its files directory and hands that
    // path to the engine (see android::set_app_dirs), so nothing here guesses the package name.
    const std::string files =
        android::files_dir().empty() ? std::string{"/data/local/tmp/obsidian"} : android::files_dir();
    paths.data_dir = files;
    paths.config_dir = files;
    paths.cache_dir = join_path(files, "cache");
    paths.asset_dir = join_path(files, "resources");
    paths.log_dir = join_path(files, "logs");
#else
    const std::string home = home_directory();
    const std::string xdg_data = environment("XDG_DATA_HOME");
    const std::string xdg_config = environment("XDG_CONFIG_HOME");
    const std::string xdg_cache = environment("XDG_CACHE_HOME");
    paths.data_dir = join_path(xdg_data.empty() ? join_path(home, ".local/share") : xdg_data,
                               "obsidian");
    paths.config_dir = join_path(xdg_config.empty() ? join_path(home, ".config") : xdg_config,
                                 "obsidian");
    paths.cache_dir = join_path(xdg_cache.empty() ? join_path(home, ".cache") : xdg_cache,
                                "obsidian");
    paths.log_dir = join_path(paths.cache_dir, "logs");
    // Assets ship next to the executable in a portable build and in the repo in a dev build.
    for (const char* candidate : {"assets", "../assets", "../../assets"}) {
        if (directory_exists(candidate)) {
            paths.asset_dir = candidate;
            break;
        }
    }
    if (paths.asset_dir.empty()) {
        paths.asset_dir = "assets";
    }
#endif
    (void)create_directories(paths.data_dir);
    (void)create_directories(paths.config_dir);
    (void)create_directories(paths.cache_dir);
    (void)create_directories(paths.log_dir);
    return paths;
}

}  // namespace obsidian::platform
