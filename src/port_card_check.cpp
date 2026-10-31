/*
 * Unreadable files on the memory card (owner decision 2026-10-31; port/docs/playability.md "Unreadable card files"). See port_card.h.
 *
 * Aurora keeps a card slot as a folder of GCI files and reads the whole folder when it mounts it (CardGciFolder::open, at CARDInit and
 * aurora_card_remount). One file it cannot take makes the open fail, and the whole card answers CARD_RESULT_IOERROR from then on: the game
 * says "THE MEMORY CARD IN SLOT A IS DAMAGED AND CANNOT BE USED." (0x63C) on every save and load, without naming the file, and its remedy
 * on a console (format) erases nothing here. This file walks the folder the way CardGciFolder::open does, before Aurora mounts it, and
 * moves every file that would fail it into "<slot folder>/_unreadable/": the rest of the card then works. Nothing is deleted or changed;
 * a moved file is not found again, so each notice is shown once.
 *
 * The rules, in Aurora's order (lib/card/CardGciFolder.cpp at the pin, CardGciFolder::open and openFile; the step letters are used below):
 *   a. an entry whose extension is not exactly ".gci" is skipped;
 *   b. a name that is not the canonical "MM-GGGG-name.gci" (is_gci_filename) is skipped;
 *   c. an entry whose status cannot be read fails the card (IOERROR);
 *   d. an entry that is not a regular file is skipped;
 *   e. a file that cannot be opened fails the card (IOERROR);
 *   f. a file shorter than its 0x40-byte header fails the card (IOERROR): MOVED;
 *   g. a file whose header's game, maker and name do not give its own file name is skipped;
 *   h. a 128th file that passed g fails the card (BROKEN, MaxFiles = 127): a whole-card cause, NOTICE only (no file is damaged, and
 *      which ones go is the player's choice);
 *   i. a header with 0 blocks, or a size other than 0x40 + blocks * 0x2000, fails the card (IOERROR): MOVED.
 * And one more, at the first CARDOpen of a file that is not on the card (CardGciFolder::openFile): when the game's own file name (its save,
 * "A4-GYFE-Yu_Gi_Oh_FK.gci") is taken on the disk by an entry skipped in b, d or g, the card fails (IOERROR) for the rest of the run;
 * CARDCreate answers EXIST for it. Such an entry is MOVED too.
 * c and e are left (a file another program holds open is not damaged; moving it away would hide a good save): they are logged and named in
 * a notice. A failed move (a read-only folder, a file in use) also leaves the card as Aurora sees it, and the notice says so.
 * A folder that cannot be listed fails the mount as a whole too: a notice names it and the reason, nothing is changed.
 */
#include "port_card.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <SDL3/SDL_iostream.h>
#include <aurora/card.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

extern "C" void port_menu_notice(const char* text, int seconds); /* port_menu.h (C++ menu library) */
extern "C" int port_save_file_convert(const uint8_t* img, size_t size, uint8_t** out, size_t* out_size, int* old_version, char* why,
                                      size_t why_size); /* port_monsters.h */

namespace fs = std::filesystem;

namespace {

constexpr size_t kHeaderSize = 0x40;   /* aurora::card::File */
constexpr size_t kBlockSize = 0x2000;  /* aurora::card::BlockSize */
constexpr int kMaxFiles = 127;         /* aurora::card::MaxFiles */
constexpr size_t kNameMax = 32;        /* CARD_FILENAME_MAX */
constexpr int kNoticeSeconds = 20;
/* The game's own save (save.c save_name; GYFE + A4 = disc id GYFEA4): the only name it opens, creates or deletes. */
constexpr const char* kGame = "GYFE";
constexpr const char* kMaker = "A4";
constexpr const char* kSaveName = "Yu_Gi_Oh_FK";

std::string g_summary; /* the menu's card line: what the start-up check set aside, or why the card cannot be used */
std::vector<std::string> g_last_notices; /* the notices of the last check (shown only with notify) */

std::string to_utf8(const fs::path& p)
{
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

fs::path from_utf8(const std::string& s)
{
#if defined(__cpp_char8_t)
    return fs::path(std::u8string(s.begin(), s.end()));
#else
    return fs::u8path(s);
#endif
}

/* Aurora's gci_filename through its exported wrapper ("" where Aurora's gives ""). The arguments are C strings: a name from the disk
 * holds no NUL, and a header field cut at an embedded NUL is too short, which Aurora's size checks refuse the same way. */
std::string gci_filename(const std::string& game, const std::string& maker, const std::string& name)
{
    char buf[64];

    if (aurora_card_gci_filename(game.c_str(), maker.c_str(), name.c_str(), buf, sizeof(buf)) == 0) {
        return {};
    }
    return buf;
}

/* Aurora's is_gci_filename. */
bool is_gci_filename(const std::string& n)
{
    if (n.size() < 13 || n.size() > 12 + kNameMax || n[2] != '-' || n[7] != '-' || n.compare(n.size() - 4, 4, ".gci") != 0) {
        return false;
    }
    return n == gci_filename(n.substr(3, 4), n.substr(0, 2), n.substr(8, n.size() - 12));
}

bool same_name_on_disk(const std::string& a, const std::string& b)
{
#if defined(_WIN32) || defined(__APPLE__)
    /* NTFS and APFS compare names without case by default: "a4-gyfe-yu_gi_oh_fk.gci" takes the save's path */
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); i++) {
        unsigned char x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x = (unsigned char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (unsigned char)(y - 'A' + 'a');
        if (x != y) {
            return false;
        }
    }
    return true;
#else
    return a == b;
#endif
}

enum class Verdict { Loaded, Skipped, Unopenable, Short, BadSize };

/* Steps c..i for one entry that passed a and b. `why` gets a reason for anything but Loaded and Skipped. */
Verdict check_file(const fs::directory_entry& entry, const std::string& disk_name, std::string& why)
{
    std::error_code ec;
    const auto path = entry.path();
    const auto status = entry.status(ec);

    if (ec) { /* c */
        why = "its folder entry cannot be read (" + ec.message() + ")";
        return Verdict::Unopenable;
    }
    if (!fs::is_regular_file(status)) { /* d */
        return Verdict::Skipped;
    }
    SDL_IOStream* io = SDL_IOFromFile(to_utf8(path).c_str(), "rb");
    if (io == nullptr) { /* e */
        why = std::string("it cannot be opened (") + SDL_GetError() + "); is another program using it?";
        return Verdict::Unopenable;
    }
    unsigned char h[kHeaderSize];
    size_t got = 0;
    while (got < sizeof(h)) {
        const size_t n = SDL_ReadIO(io, h + got, sizeof(h) - got);
        if (n == 0) {
            break;
        }
        got += n;
    }
    const Sint64 size = SDL_GetIOSize(io);
    SDL_CloseIO(io);
    if (got < sizeof(h)) { /* f */
        why = got == 0 ? "it is empty" : "it is cut off: " + std::to_string(size) + " bytes, less than a GCI header";
        return Verdict::Short;
    }
    /* g: the header's identity must give the file's own name */
    char game[5] = { 0 }, maker[3] = { 0 }, name[kNameMax + 1] = { 0 };
    std::memcpy(game, h + 0, 4);
    std::memcpy(maker, h + 4, 2);
    std::memcpy(name, h + 8, kNameMax);
    if (gci_filename(game, maker, name) != disk_name) {
        return Verdict::Skipped;
    }
    /* i (h is counted by the caller) */
    const unsigned blocks = ((unsigned)h[0x38] << 8) | h[0x39];
    if (size < (Sint64)kHeaderSize || blocks == 0 || (Uint64)size != kHeaderSize + (Uint64)blocks * kBlockSize) {
        if (blocks == 0) {
            why = "its header gives 0 blocks";
        } else {
            why = "it is " + std::to_string(size) + " bytes but its header gives " + std::to_string(blocks) + " block" +
                  (blocks == 1 ? "" : "s") + " (" + std::to_string(kHeaderSize + (Uint64)blocks * kBlockSize) +
                  " bytes): cut off or padded";
        }
        return Verdict::BadSize;
    }
    return Verdict::Loaded;
}

/* Moves `from` into `dir` under its own name or "<stem> (n)<ext>", never over an existing entry. Returns the new path, or "" with `err`. */
fs::path move_aside(const fs::path& from, const fs::path& dir, std::string& err)
{
    std::error_code ec;

    if (!fs::is_directory(dir, ec)) {
        fs::create_directory(dir, ec);
        if (ec || !fs::is_directory(dir)) {
            err = "cannot make the folder " + to_utf8(dir) + (ec ? " (" + ec.message() + ")" : std::string(" (a file has its name)"));
            return {};
        }
    }
    const auto stem = from.stem();
    const auto ext = from.extension();
    for (int n = 1; n < 1000; n++) {
        fs::path to = dir / from.filename();
        if (n > 1) {
            to = dir / fs::path(stem.native() + fs::path(" (" + std::to_string(n) + ")").native() + ext.native());
        }
#ifdef _WIN32
        if (MoveFileExW(from.c_str(), to.c_str(), 0)) { /* no MOVEFILE_REPLACE_EXISTING: fails on an existing name */
            return to;
        }
        const DWORD e = GetLastError();
        if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) {
            continue;
        }
        err = std::system_category().message((int)e);
        return {};
#else
        if (link(from.c_str(), to.c_str()) == 0) { /* fails with EEXIST instead of replacing */
            if (unlink(from.c_str()) != 0) {
                err = std::generic_category().message(errno);
                unlink(to.c_str());
                return {};
            }
            return to;
        }
        if (errno == EEXIST) {
            continue;
        }
        /* no hard links here (a directory, FAT): rename after a look, which replaces nothing that was there at the look */
        if (fs::exists(fs::symlink_status(to, ec))) {
            continue;
        }
        fs::rename(from, to, ec);
        if (!ec) {
            return to;
        }
        err = ec.message();
        return {};
#endif
    }
    err = "no free name in " + to_utf8(dir);
    return {};
}

struct Item {
    std::string name;
    std::string why;
    fs::path to;     /* empty: not moved */
    std::string err; /* why the move failed */
    bool move;       /* it had to be moved */
};

} // namespace

extern "C" void port_card_check_folder(const char* folder, int notify, PortCardCheck* out)
{
    PortCardCheck r;
    std::memset(&r, 0, sizeof(r));
    std::error_code ec;
    const fs::path dir = fs::path(from_utf8(folder)).make_preferred(); /* one kind of separator in the notices */
    const fs::path aside = dir / "_unreadable";
    const std::string save_disk = gci_filename(kGame, kMaker, kSaveName);
    std::vector<Item> items;
    bool save_loaded = false;
    std::vector<std::pair<fs::path, std::string>> skipped; /* entries skipped in a, b, d or g: one may take the save's path */

    if (!fs::is_directory(dir, ec)) {
        if (out != nullptr) {
            *out = r;
        }
        return; /* no card in the slot: Aurora reports NOCARD, nothing to check */
    }
    std::string list_error; /* why the folder cannot be listed */
    fs::directory_iterator it{ dir, ec };
    if (ec) {
        list_error = ec.message();
        printf("[card] %s: cannot list the folder (%s); Aurora cannot mount it either (a whole-card error: a notice, nothing changed)\n", folder,
               ec.message().c_str());
        r.folder_error = 1;
    }
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto& entry = *it;
        const auto path = entry.path();
        const std::string disk_name = to_utf8(path.filename());
        if (path.extension() != ".gci") { /* a ("A4-GYFE-Yu_Gi_Oh_FK.GCI" still takes the save's path on Windows) */
            skipped.emplace_back(path, disk_name);
            continue;
        }
        if (!is_gci_filename(disk_name)) { /* b */
            skipped.emplace_back(path, disk_name);
            continue;
        }
        std::string why;
        switch (check_file(entry, disk_name, why)) {
        case Verdict::Loaded:
            r.loaded++;
            if (disk_name == save_disk) {
                save_loaded = true;
            }
            break;
        case Verdict::Skipped:
            skipped.emplace_back(path, disk_name);
            break;
        case Verdict::Unopenable:
            items.push_back({ disk_name, why, {}, {}, false });
            r.unopenable++;
            break;
        case Verdict::Short:
        case Verdict::BadSize:
            items.push_back({ disk_name, why, {}, {}, true });
            break;
        }
    }
    if (ec && !r.folder_error) {
        list_error = ec.message();
        printf("[card] %s: listing the folder stopped (%s); Aurora's mount fails the same way (a whole-card error: a notice, nothing changed)\n",
               folder, ec.message().c_str());
        r.folder_error = 1;
    }
    if (!save_loaded) {
        for (const auto& s : skipped) {
            if (!save_disk.empty() && same_name_on_disk(s.second, save_disk)) {
                std::error_code e2;
                const bool is_file = fs::is_regular_file(fs::symlink_status(s.first, e2));
                items.push_back({ s.second,
                                  is_file ? "it takes the name of the game's save but its header is another file's"
                                          : "it takes the name of the game's save but is not a file",
                                  {}, {}, true });
            }
        }
    }
    for (auto& item : items) {
        if (!item.move) {
            printf("[card] %s: %s: %s. Left in place: Aurora cannot mount the card while it is there, so the game says the card is damaged\n",
                   folder, item.name.c_str(), item.why.c_str());
            continue;
        }
        item.to = move_aside(dir / from_utf8(item.name), aside, item.err);
        if (!item.to.empty()) {
            r.moved++;
            printf("[card] %s: %s: %s. Aurora would refuse the whole card for it: moved to %s\n", folder, item.name.c_str(),
                   item.why.c_str(), to_utf8(item.to).c_str());
        } else {
            r.move_failed++;
            printf("[card] %s: %s: %s. Aurora refuses the whole card for it, and moving it to %s failed (%s): the game will say the card "
                   "is damaged until the file is removed\n",
                   folder, item.name.c_str(), item.why.c_str(), to_utf8(aside).c_str(), item.err.c_str());
        }
    }
    if (r.loaded > kMaxFiles) {
        r.too_many = 1;
        printf("[card] %s: %d files of the card would load, more than the 127 a card holds: Aurora reports the card broken (the game "
               "offers to format it, which erases nothing on PC). Nothing moved: the player chooses which files go\n",
               folder, r.loaded);
    }
    std::string help;
    if (r.moved > 0) {
        help = std::to_string(r.moved) + (r.moved == 1 ? " unreadable file was" : " unreadable files were") + " set aside at start, in " +
               to_utf8(aside);
    }
    if (r.folder_error) {
        help += std::string(help.empty() ? "" : ". ") + "The folder cannot be listed (" + list_error + "): the game cannot use the card";
    } else if (r.too_many) {
        help += std::string(help.empty() ? "" : ". ") + "The folder holds " + std::to_string(r.loaded) +
                " save files, more than the 127 a card holds: move some out of it, or the game cannot use the card";
    }
    if (notify) {
        g_summary = help;
    }
    std::vector<std::string> notices;
    {
        for (const auto& item : items) {
            std::string t;
            if (!item.to.empty()) {
                t = "Memory card slot A: a damaged file was set aside.\n" + item.name + " (" + item.why + ")\nwas moved to " +
                    to_utf8(item.to) + "\nThe rest of the card can be used.";
            } else if (item.move) {
                t = "Memory card slot A: " + item.name + " cannot be read\n(" + item.why + ")\nand could not be moved to " +
                    to_utf8(aside) + " (" + item.err + ").\nThe card cannot be used until the file is removed.";
            } else {
                t = "Memory card slot A: " + item.name + "\n" + item.why + ".\nThe card cannot be used until it can be read or is removed.";
            }
            notices.push_back(t);
        }
        if (notices.size() > 4) {
            const size_t more = notices.size() - 3;
            notices.resize(3);
            notices.push_back("Memory card slot A: " + std::to_string(more) + " more damaged files; the log names each one.\nSet aside in " +
                              to_utf8(aside));
        }
        /* Whole-card causes: nothing is moved (no file is damaged; which ones go is the player's choice). */
        if (r.folder_error) {
            notices.push_back("Memory card slot A cannot be used: its folder\n" + to_utf8(dir) + "\ncannot be listed (" + list_error +
                              ").\nThe game will say the card is damaged until the folder can be read.");
        } else if (r.too_many) {
            notices.push_back("Memory card slot A holds too many files: " + std::to_string(r.loaded) + " save files are in\n" +
                              to_utf8(dir) + "\nand a memory card holds 127. Move some files out of that folder.\n"
                              "Until then the game will say the card is damaged. No file was moved.");
        }
    }
    if (notify) {
        for (const auto& t : notices) {
            port_menu_notice(t.c_str(), kNoticeSeconds);
        }
    }
    g_last_notices = notices;
    if (out != nullptr) {
        *out = r;
    }
}

/*
 * The game's save in an older layout (port/docs/monster-limit.md 6.4): the game reads a save at its own size and writes into the file
 * without resizing it, so a file of an earlier PC build (save version 1 or 2: three blocks) or of a build with another monster cap cannot
 * be read or saved by this one. Before the card mounts it is rebuilt as a version 3 file of this build's size (port_save_file_convert):
 * the original is copied to "<folder>/_backup/<name>.v<version>.gci" first (never overwritten: " (n)" when the name is taken), the new
 * file is written next to it as "<name>.tmp" and renamed over it. A file that cannot be converted (damaged, an unknown version) is left as
 * it is: the game then says what it says today.
 */
extern "C" int port_card_migrate_save(const char* folder, int notify, char* backup_out, int backup_size)
{
    std::error_code ec;
    const fs::path dir = fs::path(from_utf8(folder)).make_preferred();
    const std::string name = gci_filename(kGame, kMaker, kSaveName);
    const fs::path file = dir / from_utf8(name);
    if (backup_out != nullptr && backup_size > 0) {
        backup_out[0] = '\0';
    }
    if (name.empty() || !fs::is_regular_file(file, ec)) {
        return 0;
    }
    std::vector<uint8_t> bytes;
    {
        SDL_IOStream* io = SDL_IOFromFile(to_utf8(file).c_str(), "rb");
        if (io == nullptr) {
            return 0;
        }
        const Sint64 n = SDL_GetIOSize(io);
        if (n > (Sint64)kHeaderSize && n < (Sint64)(64u << 20)) {
            bytes.resize((size_t)n);
            if (SDL_ReadIO(io, bytes.data(), bytes.size()) != bytes.size()) {
                bytes.clear();
            }
        }
        SDL_CloseIO(io);
    }
    if (bytes.size() <= kHeaderSize) {
        return 0;
    }
    uint8_t* out = nullptr;
    size_t out_size = 0;
    int version = 0;
    char why[200];
    const int r = port_save_file_convert(bytes.data() + kHeaderSize, bytes.size() - kHeaderSize, &out, &out_size, &version, why, sizeof(why));
    if (r == 0) {
        return 0;
    }
    if (r < 0) {
        printf("[card] %s: the save (version %d) is not converted: %s; left as it is\n", folder, version, why);
        return -1;
    }
    /* 1. the backup */
    const fs::path backups = dir / "_backup";
    fs::path backup;
    fs::create_directory(backups, ec);
    for (int k = 1; k < 1000 && backup.empty(); k++) {
        const std::string b = name.substr(0, name.size() - 4) + ".v" + std::to_string(version) + (k > 1 ? " (" + std::to_string(k) + ")" : "") + ".gci";
        const fs::path p = backups / from_utf8(b);
        if (!fs::exists(fs::symlink_status(p, ec))) {
            backup = p;
        }
    }
    if (backup.empty() || !fs::copy_file(file, backup, fs::copy_options::none, ec) || ec) {
        printf("[card] %s: the save (version %d) needs converting, but its backup in %s could not be written (%s); left as it is\n", folder, version,
               to_utf8(backups).c_str(), ec ? ec.message().c_str() : "no free name");
        free(out);
        return -1;
    }
    /* 2. the new file: the GCI header with the new block count, then the converted image */
    std::vector<uint8_t> gci(kHeaderSize + out_size);
    std::memcpy(gci.data(), bytes.data(), kHeaderSize);
    const unsigned blocks = (unsigned)(out_size / kBlockSize);
    gci[0x38] = (uint8_t)(blocks >> 8);
    gci[0x39] = (uint8_t)blocks;
    std::memcpy(gci.data() + kHeaderSize, out, out_size);
    free(out);
    const fs::path tmp = dir / from_utf8(name.substr(0, name.size() - 4) + ".tmp");
    bool written = false;
    {
        SDL_IOStream* io = SDL_IOFromFile(to_utf8(tmp).c_str(), "wb");
        if (io != nullptr) {
            written = SDL_WriteIO(io, gci.data(), gci.size()) == gci.size();
            written = SDL_CloseIO(io) && written;
        }
    }
    if (written) {
        fs::rename(tmp, file, ec); /* replaces the old file (MoveFileEx with MOVEFILE_REPLACE_EXISTING on Windows) */
        written = !ec;
    }
    if (!written) {
        fs::remove(tmp, ec);
        printf("[card] %s: the save could not be rewritten; the original is unchanged (a copy is in %s)\n", folder, to_utf8(backup).c_str());
        return -1;
    }
    printf("[card] %s: the save (version %d, %zu bytes) was converted to version 3 for the larger monster list (%u blocks); the old file is in %s\n",
           folder, version, bytes.size(), blocks, to_utf8(backup).c_str());
    if (backup_out != nullptr && backup_size > 0) {
        std::snprintf(backup_out, (size_t)backup_size, "%s", to_utf8(backup).c_str());
    }
    if (notify) {
        const std::string t = "Your save was converted for the larger monster list.\nA copy of the old file is in " + to_utf8(backups);
        port_menu_notice(t.c_str(), kNoticeSeconds);
    }
    return 1;
}

extern "C" void port_card_check_slot_a(void)
{
    char path[512];
    PortCardCheck r;

    if (!port_card_slot_a_path(path, (int)sizeof(path))) {
        return;
    }
    port_card_check_folder(path, 1, &r);
    port_card_migrate_save(path, 1, nullptr, 0);
    if (r.moved + r.move_failed + r.unopenable + r.too_many + r.folder_error > 0) {
        printf("[card] slot A checked before mounting: %d loaded, %d set aside, %d could not be moved, %d could not be opened\n", r.loaded,
               r.moved, r.move_failed, r.unopenable);
    }
}

extern "C" const char* port_card_check_notice(int i)
{
    return i >= 0 && (size_t)i < g_last_notices.size() ? g_last_notices[(size_t)i].c_str() : nullptr;
}

extern "C" const char* port_card_set_aside_summary(void)
{
    return g_summary.c_str();
}
