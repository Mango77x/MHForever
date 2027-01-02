#pragma once

// The launcher's state and actions, independent of the UI toolkit: the library of the player's copies, settings,
// local identity, play statistics, and launching the game. Persisted in launcher.json in the per-user data folder.

#include "discord_presence.hpp"
#include "install/executable_preparation.hpp"
#include "json.hpp"
#include "mods.hpp"
#include "steamgriddb.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace mhf::launcher {

// One region of one game, from games/<id>/game.toml and regions/<disc>/region.toml (identification data only).
struct CatalogEntry {
    const char *game;
    const char *title;
    const char *disc_id;
    const char *version;
    const char *market;
    const char *status; // "planned" regions are recognised but not playable
    std::uint64_t dev_executable_size; // the prepared (plain) executable the recompiled code was generated from
    const char *dev_executable_sha1;
    std::uint64_t encrypted_executable_size; // PSP_GAME/SYSDIR/EBOOT.BIN on the disc; the installer accepts only listed ones
    const char *encrypted_executable_sha1;
    // Patched editions (FUComplete) keep the disc id of the disc they were made from: `sfo_disc_id` is that id, and the
    // image is this edition only when it holds `marker_file`. `edition` names its own program (mhfu-fuc) and
    // `edition_name` is shown where the region would be.
    const char *sfo_disc_id = "";
    const char *marker_file = "";
    const char *edition = "";
    const char *edition_name = "";
    // The console the game was made for (game.toml): "psp" (a disc image, an executable the installer prepares),
    // "ps2" (a disc image, played as it is), "3ds"
    // (a cartridge image the runtime reads in place, and the title's recompiled code as a library) or "wiiu" (the same,
    // with a .wua). `program_id` is a 3DS or Wii U title's id, as hex digits (region.toml), or the program a PSP edition shares with another one (mhp3-jp).
    const char *platform = "psp";
    const char *program_id = "";
    std::uint32_t steamgriddb_id = 0;          // optional numeric SteamGridDB game id (region.toml override or game.toml)
    std::uint32_t steamgriddb_fallback_id = 0; // parent game.toml SteamGridDB id when region.toml overrides steamgriddb_id
    const char *artwork_language = "en";       // preferred SteamGridDB artwork language ("en", "ja", ...) from region.toml
    // A fan translation that changes only the disc's data (Portable 3rd's): the image is this edition when the
    // `release_bytes_size` bytes of `marker_file` at `release_bytes_offset` are not the release's, whose SHA-1 is
    // `release_bytes_sha1`. Any version of any translation changes them.
    std::uint64_t release_bytes_offset = 0;
    std::uint64_t release_bytes_size = 0;
    const char *release_bytes_sha1 = "";
    const char *saves_disc_id = ""; // the copy whose saves this edition uses, as the PSP does; "": its own
    // A 3DS game's update (region.toml, [update]): its title id, which names the library of its recompiled code, the
    // version it makes the game, and its executable, which replaces the cartridge's. "" when there is none.
    const char *update_title_id = "";
    const char *update_version = "";
    std::uint64_t update_executable_size = 0;
    const char *update_executable_sha1 = "";
    // The code overlays in DATA.BIN (region.toml, [code_overlays]): the files that hold them ("63-76 5542-5808") and the
    // SHA-1 of their code (install/program_check.hpp). "" when the game has none, or they were not measured.
    const char *overlay_files = "";
    const char *overlays_sha1 = "";
    // The plain ELF at the start of the prepared executable (region.toml, [dev_executable]), the program without its
    // signature. 0 when the disc's executable is plain already, or it was not measured.
    std::uint64_t elf_size = 0;
    const char *elf_sha1 = "";
    // The encrypted executables of other prints of the release (region.toml, [[other_prints]]): the same program, signed
    // differently.
    struct Print {
        std::uint64_t size;
        const char *sha1;
    };
    std::vector<Print> other_prints = {};
    // The id the game names its save folders by, when it is not its disc's: Portable 3rd HD Ver. writes the PSP
    // release's, so that a save can move between the two.
    const char *savedata_id = "";
};

const std::vector<CatalogEntry> &catalog();

// The name of the folder a copy keeps its saves in: its disc id, or the release's for a translation of it.
std::string saves_id(const std::string &disc_id);

struct Progress {
    std::function<void(const char *phase, double fraction)> report;
};

class Launcher {
public:
    explicit Launcher(std::filesystem::path base_dir);
    // `data_dir` holds what the installer makes from the player's disc image (install/data_dir.hpp).
    Launcher(std::filesystem::path base_dir, std::filesystem::path data_dir);
    // `saves_dir` holds one memory stick per game, <saves_dir>/<DISC_ID> (install::user_saves_dir() in the real launcher).
    Launcher(std::filesystem::path base_dir, std::filesystem::path data_dir, std::filesystem::path saves_dir);

    // Everything the UI shows, as the bridge's State object.
    Json state();

    // Settings belong to a copy of a game (Home's "Game settings": video, audio, controls), except `copyImage`, which is the
    // launcher's own. set_settings() changes the copy chosen in the Library; state()["settings"] shows the same copy's values.
    void set_settings(const Json &partial);
    // The card the player chose for the games (graphics_cards.hpp): "auto", "high" or "low".
    [[nodiscard]] std::string graphics_choice();
    // The player's own cover (Library card) or banner (Home), cropped in the launcher; empty clears it.
    void set_game_art(const std::string &disc_id, const std::string &kind, const std::string &data_url);
    // The same picture as a data URL for the web UI, read from the data folder on demand.
    std::string game_art(const std::string &disc_id, const std::string &kind);
    // Optional SteamGridDB artwork download (BYOK): downloads the highest-rated cover and banner for matching copies.
    struct ArtFetchSummary {
        int games_checked = 0;
        int covers_updated = 0;
        int banners_updated = 0;
        int skipped_existing = 0;
        steamgriddb::ErrorCode error_code = steamgriddb::ErrorCode::None;
        std::string error;
    };
    using ArtFetchProgress = std::function<void(const std::string &disc_id, const std::string &title,
                                                int done, int total, bool saved_art)>;
    // True when auto-download is enabled, an API key is saved, the game has a SteamGridDB ID, and cover or banner is missing.
    bool should_auto_fetch_art(const std::string &disc_id);
    // Downloads artwork for one copy (`disc_id_filter`) or all copies (""). Never overwrites existing files when `overwrite` is false.
    ArtFetchSummary fetch_game_art(const std::string &disc_id_filter, bool overwrite,
                                   const ArtFetchProgress &progress = {},
                                   const std::atomic<bool> *cancel = nullptr);
    // The bindings the player changed in the game's own menu: the game writes them to controls_file() as it goes, and
    // this folds them into the settings (validated like any other change) and removes the file. Called when the launcher
    // starts, before a launch and when the game ends.
    void import_game_controls();
    [[nodiscard]] std::filesystem::path controls_file() const { return data_dir_ / "game_controls.txt"; }
    void set_pseudonym(const std::string &name);
    // Friends (docs/14-rooms-and-friends.md section 4): the UI keeps the list and replaces it whole; what is not a friend
    // (a 64-digit public key, a name) is dropped. `blocked` holds the keys of players whose requests are ignored.
    void set_friends(const Json &friends, const Json &blocked);
    // Friends in the game's Online tab while it runs: the launcher writes who is where and the invites to
    // game_friends_file() (the UI calls write_game_friends with {kind: "friend" | "invite", key, name, state: "offline" |
    // "launcher" | "playing", server, room}; anything else is dropped), and the game writes what the player did there
    // ("invite <key>", "dismiss <key>") to friend_actions_file(), which take_friend_actions() empties.
    [[nodiscard]] std::filesystem::path game_friends_file() const { return data_dir_ / "game_friends.txt"; }
    [[nodiscard]] std::filesystem::path friend_actions_file() const { return data_dir_ / "game_friend_actions.txt"; }
    void write_game_friends(const Json &entries);
    std::vector<std::pair<std::string, std::string>> take_friend_actions();

    // Identifies a disc image (PARAM.SFO), checks that its program is the one MHForever was made for
    // (install/program_check.hpp) and adds it to the library. Returns the game object for the UI, or an error message.
    // Thread-safe; slow (it may copy the image).
    struct AddResult {
        std::optional<Json> game;
        std::string error;
    };
    // A 3DS game (a cartridge image, .cci or .3ds, or a title, .cxi or .cia) is told by its header and title id, and used
    // where it is; whether it carries the game's update already is told by its executable. An update on its own (.cia)
    // goes to the copy in the library it is for (set_game_update).
    AddResult add_game(const std::filesystem::path &iso, const Progress &progress);
    // Checks again the copies an older launcher added, those whose file changed since and those that could not be read
    // then. True when what the UI shows changed. Thread-safe; reads some 10 MB of each such copy.
    bool recheck_copies(const std::atomic<bool> *cancel = nullptr);
    // The update of a 3DS copy (Game settings > Game update): checks that `file` is the update of `disc_id` and copies it
    // into the data folder; the copy itself is never changed. An empty `file` takes it away. The copy's saves are backed
    // up first (<saves>/<disc id>/backups/<date and time>). An error message (nothing changed), else empty.
    std::string set_game_update(const std::string &disc_id, const std::filesystem::path &file);
    // `id` is a disc id (one copy) or a game id (every copy of that game); also deletes what the installer stored.
    void remove_game(const std::string &id);
    // Which copy of a game Play, Settings and the saves use when the library holds several regions. False if the library
    // has no such supported copy.
    bool select_game(const std::string &disc_id);

    // Replaces the executable decryption this launcher uses (tests; the default is install::builtin_decryptor()).
    void set_decryptor(install::Decryptor decryptor) { decryptor_ = std::move(decryptor); }

    // Android: the game programs are libraries in the app's own folder (lib<name>.so), which the app starts; the
    // launch plan names the library there.
    void set_library_dir(std::filesystem::path dir) { library_dir_ = std::move(dir); }

    // Developer builds need the prepared executable, or for a 3DS game the library of its recompiled code
    // (<program id>.dll or .so). Returns false if `path` does not match.
    bool set_executable(const std::filesystem::path &path);

    // Everything needed to start the game, or why it can't start.
    struct LaunchPlan {
        std::string disc_id; // the copy it starts (plan_launch)
        std::filesystem::path program;
        std::vector<std::string> args;
        std::filesystem::path cwd;
        std::filesystem::path log;
        std::vector<std::pair<std::string, std::string>> env; // added to its environment: secrets, never in `args`
        std::string error;
    };
    LaunchPlan plan_launch(const std::string &game_id);
    // What Discord shows while that copy is played, started `since` (seconds since 1970): nothing when the player turned it off.
    std::optional<DiscordActivity> playing(const std::string &disc_id, std::int64_t since);
    // The game wiki (docs/17-wiki.md): the game program reads it from the player's copy (--extract-wiki) into
    // wiki_file(). `file` is where it goes; an error when the chosen copy of `game_id` has no wiki or cannot be read.
    struct WikiPlan {
        LaunchPlan launch;
        std::filesystem::path file;
    };
    WikiPlan plan_wiki(const std::string &game_id);
    // The wiki of the chosen copy of `game_id` (empty when there is none).
    std::filesystem::path wiki_file(const std::string &game_id);
    // The layout of a game's file that this launcher reads, 0 for a game without a wiki. Each game counts its own: the
    // kSchemaVersion of its reader (games/mhfu/wiki/wiki_extract.hpp, games/mh3u/wiki/wiki.hpp, games/mh4u/wiki/wiki.hpp).
    static int wiki_schema(const std::string &game_id);
    // True when `file` exists and has the layout this launcher reads for `game_id`.
    static bool wiki_current(const std::filesystem::path &file, const std::string &game_id);
    // The wishlists of the chosen copy of `game_id` (docs/31-wishlist.md), kept with its saves: one every hunter shares, and those
    // made for a hunter. `hunter` is a key of host::hunter_key(), "" for the shared list, std::nullopt for the list of the hunter last
    // played. Gives {synced, hunter, hunters, entries, owned, ownedBy}: `hunter` is the list given (the shared one when that hunter
    // has none); `hunters` those known, {key, name, own: has a list}; `entries` are the page's own ({type: "item" | "piece" |
    // "materials", ...}); `owned` is what the hunter named `ownedBy` has, as the game last wrote it ({items: {"<id>": n}, pieces:
    // {"<kind>:<id>": n}}), null before it did; for the shared list, the hunter last played. `synced`: this game writes it.
    Json wishlist(const std::string &game_id, const std::optional<std::string> &hunter = std::string());
    // Keeps the entries it can read, and gives the game the items and pieces they ask for; a hunter without a list gets one. Null
    // `entries` delete a hunter's list. Says what wishlist() does, with an `error` when it could not be done.
    Json set_wishlist(const std::string &game_id, const std::string &hunter, const Json &entries);
    // Counts a session of that copy (Home's Activity), and in the total of every game.
    void record_session(const std::string &disc_id, std::int64_t seconds);

    Json identity_backup();
    [[nodiscard]] const std::filesystem::path &base_dir() const { return base_; }
    // Where the game programs, the 3DS runtime and its code, and game.log are: the release's app/ folder, or the
    // launcher's own folder in a development build (platform.hpp, kAppDir).
    [[nodiscard]] std::filesystem::path programs_dir() const;
    [[nodiscard]] const std::filesystem::path &data_dir() const { return data_dir_; }
    // Where the saves live: the folder the player chose (Settings > Storage), else the default one given to the constructor.
    [[nodiscard]] const std::filesystem::path &saves_dir() const { return saves_dir_; }
    // Changes it. Every game's saves are copied into the new folder, except a game that already has saves there, whose
    // saves are left as they are; nothing is moved or deleted. An empty `folder` goes back to the default.
    struct SavesFolderChange {
        bool changed = false;
        int copied = 0; // games whose saves were copied
        std::string error;
    };
    SavesFolderChange set_saves_folder(const std::filesystem::path &folder);
    // Texture packs in PPSSPP's format (platforms/psp/frontend/texture_pack.hpp), one per copy of a game, kept in its
    // settings (Game settings). review_texture_pack() finds the pack in a folder the player chose (itself, a MAIN inside
    // it, PPSSPP's PSP/TEXTURES/<id>) and says which ini the release `disc_id` uses, how many textures it names and how
    // many of their images are missing; nothing changes.
    // A PS2 game's pack is in PCSX2's format instead (platforms/ps2/tools/texture_names.hpp): images named by what they replace, no ini.
    [[nodiscard]] Json review_texture_pack(const std::string &disc_id, const std::filesystem::path &chosen) const;
    // Uses the pack in `folder` for the copy `disc_id`, where it is; empty forgets it, and deletes it when it is
    // MHForever's copy. False (nothing changed) when there is no pack there for that release.
    bool set_texture_pack(const std::string &disc_id, const std::filesystem::path &folder);
    [[nodiscard]] bool is_ps2_disc(const std::string &disc_id) const;
    void set_texture_pack_enabled(const std::string &disc_id, bool enabled);
    // The text font of the copy `disc_id`: a TrueType or OpenType file of the player's, copied into the data folder
    // (fonts/<disc_id>) and passed to the game as --font. Empty `file` goes back to the default (Liberation Sans with the
    // HD text). An error message when the file is not a font (nothing changed), else empty.
    std::string set_text_font(const std::string &disc_id, const std::filesystem::path &file);
    // HunterVerse (docs/34-hunterverse.md): keeps a copy of the player's VPN certificate file, which the PSP games run the
    // VPN with; an empty path forgets it. An error message when the file cannot be used or kept, else empty.
    std::string set_hunterverse_certificate(const std::filesystem::path &file);
    // Where that copy is. Only this user can read it: the player's private key is in it.
    [[nodiscard]] std::filesystem::path hunterverse_file() const { return data_dir_ / "hunterverse.ovpn"; }
    // Freedom DX reads its options and event quests from PSP/SAVEDATA/FDXDAT on the memory stick; the folder comes with
    // the player's Freedom DX download, not on the disc. Copies the chosen folder (FDXDAT itself, or a folder holding
    // it) into the copy's saves. An error message when there is none there, else empty.
    std::string set_fdx_data(const std::string &disc_id, const std::filesystem::path &folder);
    // Whether the copy's saves hold Freedom DX's folder.
    [[nodiscard]] bool has_fdx_data(const std::string &disc_id) const;
    // Copies the pack in `folder` into the data folder (textures/<disc_id>) and uses it from there. The copy goes to a
    // hidden folder first: the pack in use stays until the copy is complete, and the copy before is kept in
    // textures/.backup/<time>. `progress` gets the share done and the file being copied, and stops the copy by returning false.
    bool install_texture_pack(const std::string &disc_id, const std::filesystem::path &folder,
                              const std::function<bool(double, const std::string &)> &progress, std::string &error);
    // The same for a pack that is not read by path: the folder an Android player chose. `copy` writes the file at an index
    // of `files` to a path, from `threads` threads at once.
    struct PackFile {
        std::string path; // in the pack, with '/'
        std::uintmax_t size = 0;
    };
    using PackCopy = std::function<bool(std::size_t file, const std::filesystem::path &to, std::string &error)>;
    bool install_texture_pack(const std::string &disc_id, const std::vector<PackFile> &files, const PackCopy &copy, unsigned threads,
                              const std::function<bool(double, const std::string &)> &progress, std::string &error);
    [[nodiscard]] std::filesystem::path installed_texture_pack(const std::string &disc_id) const;

    // Mods of a PSP game (docs/23-mods.md), kept for each copy in the data folder (mods/<disc_id>/<mod>), in the order the
    // player gives them: where two replace the same file, the higher one stays. Achievements are paused while one is on.
    struct ModImport {
        std::vector<std::string> added; // their ids
        std::string error;
    };
    // The files a mod of this copy can come in, "*.zip" each.
    [[nodiscard]] std::vector<std::string> mod_file_types(const std::string &disc_id) const;
    ModImport import_mods(const std::string &disc_id, const std::filesystem::path &from); // an archive or a folder
    // `choice`: what an equipment mod replaces (mods::Choice::key); without one it stays off.
    void set_mod(const std::string &disc_id, const std::string &mod, bool on, const std::optional<std::string> &choice = std::nullopt);
    // An option of a mod's, by its name: the value as the page shows it ("1", "0.25"). Without a name, every one goes back
    // to the author's. False: no such option, or not a value it takes.
    bool set_mod_option(const std::string &disc_id, const std::string &mod, const std::string &option, const std::string &value);
    void move_mod(const std::string &disc_id, const std::string &mod, int by);
    void remove_mod(const std::string &disc_id, const std::string &mod);
    // What the page asks for one mod: its picture (a data: address) and what it can replace.
    [[nodiscard]] Json mod_details(const std::string &disc_id, const std::string &mod);

    // Saves used to live in <launcher folder>/memstick, which an update (a new folder) leaves behind. Copies what is
    // there into the memory stick of `disc_id` once per source folder, never overwriting and never deleting the old files.
    void import_legacy_saves(const std::string &disc_id);

    // Importing saves made by a PSP or by PPSSPP (the data files are encrypted; the game decrypts them when it loads
    // them, see docs/05-runtime-hle.md section 5d). `scan_saves` looks in `source` (a memory stick folder, its
    // PSP/SAVEDATA folder, or a save folder itself) for the saves of `disc_id`; saves of another version of the game are
    // only mentioned in `note`, as their key differs and the game could not read them.
    struct SaveCandidate {
        std::string folder; // e.g. ULES01213
        std::filesystem::path path;
        std::string title;
        bool exists = false; // the player already has a save with that folder name
    };
    struct SaveScan {
        std::vector<SaveCandidate> found;
        std::string note; // why nothing was found, when it can be said
    };
    // A FUComplete copy takes the saves of the release its "fucSaveRegion" setting names (FUComplete reads those).
    SaveScan scan_saves(const std::string &disc_id, const std::filesystem::path &source);
    // Copies the chosen saves into the memory stick of `disc_id`. A save the player already has with the same folder name
    // is moved to <saves>/<disc id>/backups/<date and time>/ first, never deleted. Nothing is left half done.
    struct SaveImport {
        int imported = 0;
        std::filesystem::path backup; // where the replaced saves went (empty when none was)
        std::string error;
    };
    SaveImport import_saves(const std::string &disc_id, const std::vector<SaveCandidate> &chosen);
    // The disc id of the player's copy of `game_id` (empty when there is none).
    std::string disc_id_for(const std::string &game_id);

    // RetroAchievements, casual mode (docs/21-retroachievements.md). The player signs in once with their password, which
    // goes to RetroAchievements and is never kept: the launcher keeps the user name and the login token (sealed for the
    // user on Windows), never shows the token to the UI, and gives it to the game in its environment when achievements
    // are on. These go to the network: call them off the UI's thread. {ok, error} (and {refused} for a wrong password).
    Json ra_sign_in(const std::string &user, const std::string &password);
    void ra_sign_out();
    void ra_set_enabled(bool on);
    // The achievements of the copy `disc_id`, with the player's unlocks: {ok, title, iconUrl, unlocked, total, points,
    // pointsTotal, achievements: [{id, title, description, points, badgeUrl, unlocked, rarity}]} or {ok: false, error,
    // unknownCopy}. Also refreshes the account's points.
    Json ra_game(const std::string &disc_id);

private:
    LaunchPlan plan_launch_files(const std::string &game_id); // plan_wiki(): the program and what it reads
    void load();
    void save();
    AddResult add_3ds_game(const std::filesystem::path &file, const Progress &progress);
    AddResult add_wiiu_game(const std::filesystem::path &file, const Progress &progress);
    void plan_wiiu_launch(LaunchPlan &plan, const CatalogEntry &entry, const std::filesystem::path &image,
                          const std::filesystem::path &code, const Json &s);
    void plan_3ds_launch(LaunchPlan &plan, const CatalogEntry &entry, const std::filesystem::path &image,
                         const std::filesystem::path &code, const std::filesystem::path &update,
                         const Json &settings); // mutex_ held
    void apply_settings(const std::string &disc_id, const Json &partial); // mutex_ held; "" = no copy yet
    bool store_game_art_bytes(const std::string &disc_id, const std::string &kind,
                              const std::vector<std::uint8_t> &bytes, bool is_png, bool overwrite);
    void plan_ps2_launch(LaunchPlan &plan, const CatalogEntry &entry, const std::filesystem::path &image, const Json &s);
    void add_ra_sign_in(LaunchPlan &plan, const CatalogEntry &entry) const;
    // The mods of a copy as their folders hold them, read once and again after a change, with what is wrong with the
    // files they replace in this copy (it reads the copy's DATA.BIN). All with mutex_ held.
    struct ModShelf {
        mods::Numbering numbering = mods::Numbering::none;
        std::vector<mods::Mod> mods;
        std::vector<std::string> warnings; // one for each mod
    };
    [[nodiscard]] std::filesystem::path mods_folder(const std::string &disc_id) const;
    const ModShelf &mod_shelf(const CatalogEntry &entry);
    [[nodiscard]] std::filesystem::path copy_image(std::string_view disc_id) const; // empty: no such copy
    void check_title_mods(const CatalogEntry &entry, ModShelf &shelf); // a 3DS game's
    // The mods in the player's order, with the settings of each: what is on, and what it replaces.
    struct ModUse {
        const mods::Mod *mod = nullptr;
        const std::string *warning = nullptr;
        bool on = false;
        std::string choice;
        std::map<std::uint32_t, std::filesystem::path> files; // when it is on
        std::vector<mhfu::ModOption> options;                 // with the player's values
    };
    std::vector<ModUse> mods_in_order(const CatalogEntry &entry);
    Json mods_state(const CatalogEntry &entry);
    // The list of replaced files and changes to the code for the game program; empty when no mod is on.
    std::filesystem::path write_mod_list(const CatalogEntry &entry);
    // `updated`: the code of the game with its update (3DS).
    std::filesystem::path find_executable(const CatalogEntry &entry, bool updated = false);
    // The updated game's code comes as its difference from the game's (code_patch.hpp), and is rebuilt on the player's PC
    // the first time it is needed, or when another release of MHForever brings another one: a second or two. What is
    // missing for that, else empty. Takes mutex_ only to look.
    std::string prepare_update_code(const CatalogEntry &entry, const Progress &progress = {});
    // The game's own code: where the release has it, except on Android, whose app carries it compressed and takes it out here.
    // What went wrong, else empty.
    std::string prepare_code(const CatalogEntry &entry, const Progress &progress = {});
    const CatalogEntry *entry_for(const std::string &disc_id) const;
    std::string nostr_key() const;
    std::string ra_token() const; // mutex_ held: the saved token, unsealed (empty when signed out)

    std::filesystem::path base_;
    std::filesystem::path library_dir_; // set_library_dir()
    std::filesystem::path file_;
    std::filesystem::path wishlist_folder(const std::string &game_id, std::string *game = nullptr);
    std::mutex mutex_;
    Json data_;
    std::map<std::string, ModShelf> mod_shelves_; // by disc id
    std::string launched_disc_; // the copy plan_launch() last prepared: where the game's own control changes belong
    std::filesystem::path data_dir_;
    std::filesystem::path default_saves_dir_;
    std::filesystem::path saves_dir_;
    install::Decryptor decryptor_;
};

} // namespace mhf::launcher
