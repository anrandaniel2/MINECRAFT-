// Filesystem helpers with no third-party dependency.
//
// Resource packs, settings and cached meshes are all plain files; this header is the only place
// that knows about platform path conventions.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "obsidian/base/result.hpp"

namespace obsidian::platform {

[[nodiscard]] bool file_exists(std::string_view path);
[[nodiscard]] bool directory_exists(std::string_view path);
[[nodiscard]] base::Result<std::string> read_text_file(std::string_view path);
[[nodiscard]] base::Result<std::vector<std::uint8_t>> read_binary_file(std::string_view path);
[[nodiscard]] base::Status write_text_file(std::string_view path, std::string_view contents);
[[nodiscard]] base::Status write_binary_file(std::string_view path, const std::uint8_t* data,
                                             std::size_t size);
[[nodiscard]] base::Status create_directories(std::string_view path);
// Direct children of `path`, names only, unsorted.
[[nodiscard]] base::Result<std::vector<std::string>> list_directory(std::string_view path);
// Recursive match for files with the given extension (".json", ".png"); used by pack scanning.
[[nodiscard]] base::Result<std::vector<std::string>> find_files(std::string_view root,
                                                               std::string_view extension);
[[nodiscard]] std::string join_path(std::string_view left, std::string_view right);
[[nodiscard]] std::string file_name(std::string_view path);
[[nodiscard]] std::string extension_of(std::string_view path);

}  // namespace obsidian::platform
