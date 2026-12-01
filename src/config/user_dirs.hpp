// SPDX-License-Identifier: GPL-3.0-or-later
// The per-user data folder of an end-user GUI build: settings, ROM images,
// the global keymap and connection profiles in one place. On Windows the
// root is %APPDATA%\em34xx (em34xxw finds %APPDATA% with SHGetFolderPathW);
// the root is injected, so tests use a temporary directory.
//
//   <root>/settings.toml     application settings (config/settings.hpp)
//   <root>/keymap.toml       the global host keymap (docs/keyboard.md)
//   <root>/roms/             ROM images, verified by SHA-256 (roms/ROMS.md)
//   <root>/profiles/*.em34xx connection profiles (config/profile.hpp)
//   <root>/output/           output trays: profiles/<name>/ per profile,
//                            unsaved/ (tray/output_tray.hpp); renaming or
//                            deleting a profile renames or deletes its tray
//   <root>/<model>.nvram     battery-backed RAM image per model
//
// Paths are UTF-8 std::strings; std::filesystem::u8path makes them wide on
// Windows.
#pragma once

#include "rom/romset.hpp"

#include <string>
#include <vector>

namespace em34xx {

class Model;
struct ModelVariant;

class UserDirs {
public:
    explicit UserDirs(std::string root);

    const std::string& root() const { return root_; }
    std::string roms() const;
    std::string profiles() const;
    std::string settings_file() const;
    std::string keymap_file() const;
    // <root>/tube.burn: the wear of the one tube (present/burn_in.hpp).
    std::string tube_file() const;
    std::string nvram_file(const std::string& model) const;
    // <root>/<model>.eeprom: the model's setup EEPROM (monitor alignment).
    std::string eeprom_file(const std::string& model) const;

    // Create the root, roms/ and profiles/ when missing.
    bool ensure(std::string& error) const;

    // --- profiles ---------------------------------------------------------
    static constexpr const char* kProfileExtension = ".em34xx";
    // Profile names (file names without the extension), sorted
    // case-insensitively.
    std::vector<std::string> list_profiles() const;
    std::string profile_path(const std::string& name) const;
    bool profile_exists(const std::string& name) const;
    // A name usable as a file name everywhere: not empty, no path
    // separators or characters Windows forbids, no trailing dot or space,
    // not a reserved device name.
    static bool valid_profile_name(const std::string& name, std::string& why);
    // `base`, or "base (2)", "base (3)"... whichever does not exist yet.
    std::string unique_profile_name(const std::string& base) const;
    bool rename_profile(const std::string& from, const std::string& to, std::string& error) const;
    bool copy_profile(const std::string& from, const std::string& to, std::string& error) const;
    bool delete_profile(const std::string& name, std::string& error) const;

    // --- ROMs ----------------------------------------------------------------
    // Copy a ROM image into roms/. A dump that is some model's known-good
    // image is stored under that model's file name, whatever it was called;
    // otherwise under its own file name (`note` then says it was not
    // recognised). `stored_as` is the file name in roms/.
    bool import_rom(const std::string& source, std::string& stored_as, std::string& note,
                    std::string& error) const;
    bool remove_rom(const std::string& file, std::string& error) const;

private:
    std::string root_;
};

// <appdata>/em34xx
std::string user_dirs_root(const std::string& appdata);

// One line of a ROM manager: a ROM some model needs, and its state in the
// ROM folder.
struct RomStatusRow {
    std::string model;          // "3477"
    std::string model_status;   // "bring-up", "rom-incomplete"...
    RomSpec spec;
    RomFileStatus status;
};
// Every model's ROMs (placeholders without ROM specs have none).
std::vector<RomStatusRow> rom_status(const std::string& rom_dir);
// Whether every ROM image `variant` of `model` needs is present and
// loadable; without a variant, whether any variant's are.
bool model_roms_ready(const Model& model, const std::string& rom_dir, const ModelVariant* variant = nullptr);
// The first variant of `model` whose images are all there; null when none.
const ModelVariant* first_ready_variant(const Model& model, const std::string& rom_dir);
// The models that can run now: runnable_models() with a variant whose ROMs
// are all there. A front end needs one of them to start; the others stay
// selectable once their images are imported.
std::vector<const Model*> ready_models(const std::string& rom_dir);
// The ROMs `variant` needs and cannot load from rom_dir (missing,
// unreadable, wrong size, known bad); empty when it is ready. Without a
// variant: empty when any variant is ready, else the model's first variant's.
std::vector<RomStatusRow> unusable_roms(const Model& model, const std::string& rom_dir,
                                        const ModelVariant* variant = nullptr);
// The same as text for a message, one line per image:
// "54g0010.bin - system ROM (80000-FFFFF, reset vector): missing".
std::string unusable_roms_text(const Model& model, const std::string& rom_dir, const ModelVariant* variant = nullptr);

// Which terminal a front end starts as.
struct StartModel {
    // The model and variant to run: the wanted ones when their ROMs are
    // there, else the first model and variant that are ready; null when no
    // model has its ROMs.
    const Model* model = nullptr;
    const ModelVariant* variant = nullptr;
    // The wanted model and variant when it is a runnable model whose ROMs
    // are not all there (the user is told which files and may import them);
    // else null.
    const Model* wanted_unready = nullptr;
    const ModelVariant* wanted_variant = nullptr;
};
// `wanted`: the variant id or model name a profile asks for ("" or an
// unknown or not yet runnable name: no preference). A bare model name is
// satisfied by any of its variants.
StartModel choose_start_model(const std::string& wanted, const std::string& rom_dir);

} // namespace em34xx
