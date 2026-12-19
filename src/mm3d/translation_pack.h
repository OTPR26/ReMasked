// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace MM3D::TranslationPack {

inline constexpr std::string_view kActiveSubdir = "mm3d-translations/active/romfs/";
inline constexpr std::string_view kActiveRootSubdir = "mm3d-translations/active/";
inline constexpr std::string_view kMetaFileName = "pack.txt";

inline std::string ToLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char c : input) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

// ReMasked's single-screen HUD layouts must never be overwritten by an
// imported fan translation pack so menus and prompts stay intact.
inline bool IsProtectedLayoutPath(std::string_view normalized_rel_path) {
    const std::string lower = ToLowerAscii(normalized_rel_path);
    static constexpr std::array<std::string_view, 6> kProtected{{
        "layout/joker.main.new.gar",
        "layout/joker.main.play.gar",
        "layout/joker.main.play.submenu.gar",
        "layout/joker.main.gar",
        "layout/joker.gar",
        "layout/joker.mfpj",
    }};
    for (const auto protected_path : kProtected) {
        if (lower == protected_path) return true;
    }
    return false;
}

// Normalizes a candidate path inside a fan translation folder or archive to a
// clean RomFS-relative path (e.g. "message/us/use.gmsg" or "font/...").
// Accepts "romfs/...", "<title_id>/romfs/...", "<pack_name>/romfs/...", or
// direct "message/...", "font/...", "layout/...", "actors/...", "ui/...",
// "sound/..." roots. Returns nullopt for invalid, traversal, or non-RomFS files.
inline std::optional<std::string> NormalizeRelativePath(std::string_view raw) {
    std::string path(raw);
    std::replace(path.begin(), path.end(), '\\', '/');
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    while (!path.empty() && path.back() == '/') path.pop_back();
    if (path.empty()) return std::nullopt;

    // Reject drive letters, traversal segments, and macOS metadata junk.
    if (path.find(':') != std::string::npos) return std::nullopt;
    const std::string lower = ToLowerAscii(path);
    if (lower.find("__macosx/") != std::string::npos || lower.ends_with("/.ds_store") ||
        lower == ".ds_store") {
        return std::nullopt;
    }

    // Prefer anything nested under a "romfs/" directory segment.
    std::string rel;
    if (lower.starts_with("romfs/")) {
        rel = path.substr(6);
    } else if (const auto pos = lower.find("/romfs/"); pos != std::string::npos) {
        rel = path.substr(pos + 7);
    } else {
        static constexpr std::array<std::string_view, 7> kKnownRoots{{
            "message/", "font/", "layout/", "actors/", "ui/", "sound/", "region/",
        }};
        bool matched = false;
        for (const auto root : kKnownRoots) {
            if (lower.starts_with(root)) {
                rel = path;
                matched = true;
                break;
            }
            const std::string needle = "/" + std::string(root);
            if (const auto pos = lower.find(needle); pos != std::string::npos) {
                rel = path.substr(pos + 1);
                matched = true;
                break;
            }
        }
        if (!matched) return std::nullopt;
    }

    if (rel.empty() || rel.front() == '/') return std::nullopt;
    // Validate every path component.
    std::size_t start = 0;
    while (start <= rel.size()) {
        const std::size_t slash = rel.find('/', start);
        const std::string_view part =
            slash == std::string::npos ? std::string_view(rel).substr(start)
                                       : std::string_view(rel).substr(start, slash - start);
        if (part.empty() || part == "." || part == "..") return std::nullopt;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return rel;
}

struct InstallSummary {
    bool ok = false;
    std::size_t copied_files = 0;
    std::size_t skipped_protected = 0;
    std::string pack_name;
    std::string error;
};

inline bool HasActiveFiles(const std::filesystem::path& load_dir) {
    std::error_code ec;
    const auto romfs_dir = load_dir / kActiveSubdir;
    if (!std::filesystem::is_directory(romfs_dir, ec)) return false;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(romfs_dir, ec)) {
        if (!ec && entry.is_regular_file(ec)) return true;
    }
    return false;
}

inline std::string ActiveDescription(const std::filesystem::path& load_dir) {
    if (!HasActiveFiles(load_dir)) return "No custom translation pack installed.";
    std::ifstream meta(load_dir / kActiveRootSubdir / kMetaFileName);
    std::string line;
    if (meta && std::getline(meta, line) && !line.empty()) return line;
    return "Custom translation pack installed.";
}

inline bool RemoveActive(const std::filesystem::path& load_dir) {
    std::error_code ec;
    std::filesystem::remove_all(load_dir / kActiveRootSubdir, ec);
    return !ec;
}

inline InstallSummary InstallFromDirectory(const std::filesystem::path& source_dir,
                                           const std::filesystem::path& load_dir) {
    InstallSummary summary;
    std::error_code ec;
    if (!std::filesystem::is_directory(source_dir, ec)) {
        summary.error = "Selected translation folder does not exist.";
        return summary;
    }
    const auto active_root = load_dir / kActiveRootSubdir;
    const auto stage_root = load_dir / "mm3d-translations/.staging";
    const auto stage_romfs = stage_root / "romfs";
    std::filesystem::remove_all(stage_root, ec);
    ec.clear();
    std::filesystem::create_directories(stage_romfs, ec);
    if (ec) {
        summary.error = "Could not create translation staging directory.";
        return summary;
    }

    summary.pack_name = source_dir.filename().string();
    if (summary.pack_name.empty()) summary.pack_name = "Translation pack";

    for (const auto& entry : std::filesystem::recursive_directory_iterator(source_dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file(ec)) continue;
        const auto rel_raw = std::filesystem::relative(entry.path(), source_dir, ec).generic_string();
        if (ec) {
            ec.clear();
            continue;
        }
        const auto norm = NormalizeRelativePath(rel_raw);
        if (!norm.has_value()) continue;
        if (IsProtectedLayoutPath(*norm)) {
            ++summary.skipped_protected;
            continue;
        }
        const auto dst = stage_romfs / std::filesystem::path(*norm);
        std::filesystem::create_directories(dst.parent_path(), ec);
        if (ec) {
            summary.error = "Could not create folder for " + *norm;
            std::filesystem::remove_all(stage_root, ec);
            return summary;
        }
        std::filesystem::copy_file(entry.path(), dst, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            summary.error = "Could not copy " + *norm;
            std::filesystem::remove_all(stage_root, ec);
            return summary;
        }
        ++summary.copied_files;
    }

    if (summary.copied_files == 0) {
        std::filesystem::remove_all(stage_root, ec);
        summary.error =
            "No RomFS translation files found (expected romfs/ or message/, font/, layout/ subfolders).";
        return summary;
    }

    {
        std::ofstream meta(stage_root / kMetaFileName, std::ios::trunc);
        meta << "Installed: " << summary.pack_name << " (" << summary.copied_files
             << (summary.copied_files == 1 ? " file)" : " files)");
        if (summary.skipped_protected > 0) {
            meta << " — " << summary.skipped_protected << " ReMasked HUD layout(s) preserved";
        }
        meta << "\n";
    }

    std::filesystem::remove_all(active_root, ec);
    ec.clear();
    std::filesystem::create_directories(active_root.parent_path(), ec);
    std::filesystem::rename(stage_root, active_root, ec);
    if (ec) {
        summary.error = "Could not activate imported translation pack.";
        std::filesystem::remove_all(stage_root, ec);
        return summary;
    }
    summary.ok = true;
    return summary;
}

} // namespace MM3D::TranslationPack
