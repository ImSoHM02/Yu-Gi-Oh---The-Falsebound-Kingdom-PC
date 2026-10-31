/*
 * Self test of the memory card's set-aside check (--selftest, called from port_selftest.c; port_card_check.cpp, playability.md
 * "Unreadable card files"). Each case builds a folder of made-up GCI files under the system's temporary folder, runs
 * port_card_check_folder on it without notices, and checks what was moved into _unreadable/ and what stayed. No real card is touched;
 * the folders are removed at the end. The game's own load and save next to a set-aside file are checked live by card_flows.py.
 *
 * Aurora itself is the referee: each folder is also mounted by Aurora's own CardGciFolder (its private header, from the pinned checkout;
 * a change there breaks this build on purpose), before and after the check, followed by the game's CARDOpen of its save. A broken card
 * must be refused before and usable after, a good card usable both times with the same files, and a whole-card cause left as it was.
 */
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include "port_card.h"
#include "port_loop.h"

#include "lib/card/CardGciFolder.hpp" /* Aurora's GCI folder (the Aurora checkout is on this file's include path, port/CMakeLists.txt) */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <sddl.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

int failures;

void check(bool ok, const std::string& what)
{
    printf("[selftest] %s: card check: %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) {
        failures++;
    }
}

const char* kSave = "A4-GYFE-Yu_Gi_Oh_FK.gci";

/* A GCI file: the 0x40-byte header (game, maker, name, block count at 0x38) and `blocks` zero blocks; `size` overrides the length. */
std::vector<unsigned char> gci(const char* game, const char* maker, const char* name, unsigned blocks, long long size = -1)
{
    std::vector<unsigned char> b(0x40 + (size_t)blocks * 0x2000, 0);
    std::memcpy(&b[0], game, 4);
    std::memcpy(&b[4], maker, 2);
    b[6] = 0xFF;
    std::memcpy(&b[8], name, std::strlen(name));
    b[0x38] = (unsigned char)(blocks >> 8);
    b[0x39] = (unsigned char)blocks;
    if (size >= 0) {
        b.resize((size_t)size, 0xAB);
    }
    return b;
}

std::vector<unsigned char> save(long long size = -1)
{
    return gci("GYFE", "A4", "Yu_Gi_Oh_FK", 3, size);
}

void put(const fs::path& p, const std::vector<unsigned char>& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!b.empty()) {
        f.write(reinterpret_cast<const char*>(b.data()), (std::streamsize)b.size());
    }
}

std::vector<unsigned char> get(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<unsigned char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool has(const fs::path& p)
{
    std::error_code ec;
    return fs::exists(fs::symlink_status(p, ec));
}

fs::path g_root;

/* What Aurora makes of a folder: its mount, then the game's first CARDOpen (save.c opens its save before it saves or loads). */
struct AuroraView {
    int mount;   /* getError after open: 0 READY, -5 IOERROR, -6 BROKEN */
    int loaded;  /* files on the mounted card */
    int open;    /* openFile of the save: 0 found, -4 NOFILE, -5 IOERROR (the card is damaged from then on) */
    bool usable() const { return mount == 0 && (open == 0 || open == -4); }
};

AuroraView aurora_view(const fs::path& d)
{
    aurora::card::CardGciFolder card;
    aurora::card::FileHandle h;
    int32_t bytes = 0, files = 0;
    AuroraView v;

    card.InitCard("GYFE", "A4");
    card.open(d);
    v.mount = (int)card.getError();
    card.getFreeBlocks(bytes, files);
    v.loaded = v.mount == 0 ? 127 - files : 0;
    v.open = (int)card.openFile("Yu_Gi_Oh_FK", h);
    return v;
}

std::string str(const AuroraView& v)
{
    return "Aurora: mount " + std::to_string(v.mount) + ", " + std::to_string(v.loaded) + " files, CARDOpen " + std::to_string(v.open);
}

/* A fresh case folder. */
fs::path fresh(const char* name)
{
    std::error_code ec;
    fs::path d = g_root / name;
    fs::remove_all(d, ec);
    fs::create_directories(d, ec);
    return d;
}

PortCardCheck run(const fs::path& d)
{
    PortCardCheck r;
    const auto s = d.u8string();
    port_card_check_folder(reinterpret_cast<const char*>(s.c_str()), 0, &r);
    return r;
}

/* One broken file alone in a folder: moved with its bytes, nothing else. */
void moved_alone(const char* label, const char* file, const std::vector<unsigned char>& bytes)
{
    fs::path d = fresh(label);
    put(d / file, bytes);
    const AuroraView before = aurora_view(d);
    PortCardCheck r = run(d);
    const AuroraView after = aurora_view(d);
    check(r.moved == 1 && r.loaded == 0 && r.move_failed == 0 && !has(d / file) && has(d / "_unreadable" / file) &&
              get(d / "_unreadable" / file) == bytes,
          std::string(label) + ": set aside into _unreadable/ with its bytes unchanged");
    check(!before.usable() && after.usable() && after.loaded == 0,
          std::string(label) + ": Aurora refused the card before and takes it after (" + str(before) + "; after: " + str(after) + ")");
}

} // namespace

extern "C" int port_selftest_card(void)
{
    std::error_code ec;
    failures = 0;
    g_root = fs::temp_directory_path(ec) / ("fk_card_selftest_" + std::to_string(
#ifdef _WIN32
                                                                       (unsigned long)GetCurrentProcessId()
#else
                                                                       (unsigned long)getpid()
#endif
                                                                           ));
    fs::remove_all(g_root, ec);

    /* the files Aurora's mount refuses (CardGciFolder::open, steps f and i) */
    moved_alone("truncated", kSave, save(0x2040));
    moved_alone("padded", kSave, save(0x40 + 3 * 0x2000 + 100));
    {
        auto b = save();
        b[0x39] = 2; /* 3 blocks of data, the header says 2 */
        moved_alone("wrong block count", kSave, b);
    }
    moved_alone("zero blocks", "01-GZZE-zero.gci", gci("GZZE", "01", "zero", 0));
    moved_alone("zero-length", "01-GZZE-empty.gci", {});
    moved_alone("shorter than the header", "01-GZZE-short.gci", std::vector<unsigned char>(0x20, 1));
    moved_alone("another game's cut-off file", "01-GZZE-dummy.gci", gci("GZZE", "01", "dummy", 2, 0x40 + 0x2000));

    { /* what Aurora skips or loads stays where it is */
        fs::path d = fresh("kept");
        const auto other = gci("GZZE", "01", "dummy", 1);
        put(d / "01-GZZE-dummy.gci", other);                 /* another game's valid file */
        put(d / kSave, save());                              /* this game's valid save */
        put(d / "notes.txt", { 'h', 'i' });                  /* not a GCI file */
        put(d / "empty.gci", {});                            /* zero bytes, but not a canonical name: skipped (step b) */
        put(d / "GYFE_Yu_Gi_Oh_FK.gci", save(0x100));         /* a Dolphin-style export name: skipped, even cut off */
        put(d / "01-GZZE-other.GCI", {});                    /* not ".gci" exactly: skipped (step a) */
        put(d / "A4-GYFE-Yu_Gi_Oh_FK (copy).gci", save());  /* a renamed copy: its header is the save's, the name is not: skipped */
        fs::create_directory(d / "01-GZZE-folder.gci", ec);  /* not a regular file: skipped (step d) */
        fs::create_directory(d / "_deleted", ec);           /* Aurora's deleted files: not scanned */
        put(d / "_deleted" / "A4-GYFE-x.gci", {});
        const AuroraView before = aurora_view(d);
        PortCardCheck r = run(d);
        const AuroraView after = aurora_view(d);
        check(before.usable() && after.usable() && before.open == 0 && after.loaded == r.loaded,
              "kept: Aurora takes the card before and after, with the same files and the save (" + str(after) + ")");
        check(r.moved == 0 && r.loaded == 2 && r.unopenable == 0 && r.move_failed == 0 && !has(d / "_unreadable"),
              "valid files, other games' valid files, names Aurora skips: nothing set aside (" + std::to_string(r.loaded) + " loaded)");
        check(get(d / "01-GZZE-dummy.gci") == other && get(d / kSave) == save() && has(d / "notes.txt") && has(d / "empty.gci") &&
                  has(d / "GYFE_Yu_Gi_Oh_FK.gci") && has(d / "01-GZZE-other.GCI") && has(d / "A4-GYFE-Yu_Gi_Oh_FK (copy).gci") &&
                  has(d / "01-GZZE-folder.gci"),
              "every kept file is still there with its bytes");
    }
    { /* a good save next to a broken file of another game: only the broken one moves */
        fs::path d = fresh("save next to a broken file");
        put(d / kSave, save());
        put(d / "01-GZZE-broken.gci", gci("GZZE", "01", "broken", 4, 0x40 + 0x2000));
        const AuroraView before = aurora_view(d);
        PortCardCheck r = run(d);
        const AuroraView after = aurora_view(d);
        check(!before.usable() && after.usable() && after.open == 0 && after.loaded == 1,
              "save next to a broken file: Aurora refused the card before; after, it finds the save (" + str(after) + ")");
        check(r.moved == 1 && r.loaded == 1 && get(d / kSave) == save() && has(d / "_unreadable" / "01-GZZE-broken.gci"),
              "the save stays and loads; the broken file is set aside");
        r = run(d);
        check(r.moved == 0 && r.loaded == 1, "a second check finds nothing more (the notice is shown once)");
    }
    { /* a name taken in _unreadable/: a suffix, nothing overwritten */
        fs::path d = fresh("collision");
        fs::create_directories(d / "_unreadable", ec);
        const std::vector<unsigned char> older(10, 7);
        put(d / "_unreadable" / kSave, older);
        put(d / "_unreadable" / "A4-GYFE-Yu_Gi_Oh_FK (2).gci", older);
        put(d / kSave, save(0x2040));
        PortCardCheck r = run(d);
        check(aurora_view(d).usable(), "collision: Aurora takes the card after");
        check(r.moved == 1 && !has(d / kSave) && get(d / "_unreadable" / kSave) == older &&
                  get(d / "_unreadable" / "A4-GYFE-Yu_Gi_Oh_FK (2).gci") == older &&
                  get(d / "_unreadable" / "A4-GYFE-Yu_Gi_Oh_FK (3).gci") == save(0x2040),
              "a taken name in _unreadable/ gets the next free suffix; the files already there are untouched");
    }
    { /* the move fails: _unreadable is a file, so the folder cannot be made */
        fs::path d = fresh("move fails");
        put(d / "_unreadable", { 'x' });
        put(d / kSave, save(0x2040));
        PortCardCheck r = run(d);
        check(!aurora_view(d).usable(), "move fails: Aurora still refuses the card (today's behaviour)");
        check(r.moved == 0 && r.move_failed == 1 && get(d / kSave) == save(0x2040) && get(d / "_unreadable") == std::vector<unsigned char>{ 'x' },
              "a move that fails leaves the file and the card as Aurora sees them (damaged), and reports it");
    }
#ifdef _WIN32
    { /* a file another program holds open with no sharing: not opened, so not judged and not moved */
        fs::path d = fresh("in use");
        put(d / kSave, save(0x2040));
        HANDLE h = CreateFileW((d / kSave).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        PortCardCheck r = run(d);
        const AuroraView v = aurora_view(d);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
        check(!v.usable() && aurora_view(d).mount == -5,
              "in use: Aurora refuses the card while another program holds the file, and on the cut file once it is free");
        check(h != INVALID_HANDLE_VALUE && r.unopenable == 1 && r.moved == 0 && has(d / kSave),
              "a file in use by another program is left in place and reported");
    }
#endif
    { /* the save's name taken by something Aurora skips: the game's first CARDOpen would fail the card */
        fs::path d = fresh("save name taken by another file");
        const auto other = gci("GZZE", "01", "dummy", 3);
        put(d / kSave, other);
        AuroraView before = aurora_view(d);
        PortCardCheck r = run(d);
        AuroraView after = aurora_view(d);
        check(before.mount == 0 && before.open == -5 && after.usable() && after.open == -4,
              "save name taken by another file: Aurora mounts the card but the game's CARDOpen damages it; after, the save is just missing (" +
                  str(before) + ")");
        check(r.moved == 1 && !has(d / kSave) && get(d / "_unreadable" / kSave) == other,
              "a file under the save's name whose header is another file's is set aside");
        d = fresh("save name taken by a folder");
        fs::create_directories(d / kSave / "inner", ec);
        before = aurora_view(d);
        r = run(d);
        check(before.open == -5 && aurora_view(d).usable(), "save name taken by a folder: CARDOpen damaged the card before, not after");
        check(r.moved == 1 && !has(d / kSave) && has(d / "_unreadable" / kSave / "inner"), "a folder under the save's name is set aside");
#if defined(_WIN32) || defined(__APPLE__)
        d = fresh("save name in other case");
        put(d / "a4-gyfe-yu_gi_oh_fk.gci", save());
        before = aurora_view(d);
        r = run(d);
        check(before.open == -5 && aurora_view(d).usable(), "save name in other case: CARDOpen damaged the card before, not after");
        check(r.moved == 1 && has(d / "_unreadable" / "a4-gyfe-yu_gi_oh_fk.gci"),
              "the save under its name in other case (the same path here, but not the canonical name) is set aside");
#endif
    }
    { /* more files than a card holds: a whole-card cause, reported and left */
        fs::path d = fresh("too many");
        for (int i = 0; i < 128; i++) {
            char n[16];
            snprintf(n, sizeof(n), "d%03d", i);
            put(d / ("01-GZZE-" + std::string(n) + ".gci"), gci("GZZE", "01", n, 1));
        }
        PortCardCheck r = run(d);
        check(aurora_view(d).mount == -6, "too many: Aurora reports the card broken (CARD_RESULT_BROKEN), as before the check");
        check(r.too_many == 1 && r.moved == 0 && r.loaded == 128 && !has(d / "_unreadable"),
              "128 valid files: reported as a whole-card cause, nothing moved");
        const char* n0 = port_card_check_notice(0);
        const std::string folder(reinterpret_cast<const char*>(fs::path(d).make_preferred().u8string().c_str()));
        check(n0 != nullptr && port_card_check_notice(1) == nullptr && std::strstr(n0, "too many files") != nullptr &&
                  std::strstr(n0, "128 save files") != nullptr && std::strstr(n0, folder.c_str()) != nullptr &&
                  std::strstr(n0, "Move some files out") != nullptr,
              "128 valid files: one notice naming the folder and the count, asking to move some files out");
        int count = 0;
        for (const auto& e : fs::directory_iterator(d)) {
            count += e.is_regular_file() ? 1 : 0;
        }
        check(count == 128, "128 valid files: all still in the folder after the notice");
        fs::remove(d / "01-GZZE-d127.gci");
        r = run(d);
        check(r.too_many == 0 && r.loaded == 127 && port_card_check_notice(0) == nullptr && aurora_view(d).mount == 0,
              "127 valid files: no notice, Aurora mounts the card");
    }
    { /* a folder that cannot be listed: a whole-card cause, a notice, nothing changed */
        fs::path d = g_root / "unlistable";
        std::error_code e2;
        bool made = false;
#ifdef _WIN32
        /* Everyone is denied FILE_LIST_DIRECTORY (0x1) and allowed the rest, so the folder exists but FindFirstFile fails; it can still
         * be deleted (DELETE is allowed). */
        PSECURITY_DESCRIPTOR sd = nullptr;
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;0x1;;;WD)(A;;FA;;;WD)", SDDL_REVISION_1, &sd, nullptr)) {
            SECURITY_ATTRIBUTES sa = { sizeof(sa), sd, FALSE };
            made = CreateDirectoryW(d.wstring().c_str(), &sa) != 0;
            LocalFree(sd);
        }
#else
        made = geteuid() != 0 && mkdir(d.c_str(), 0) == 0; /* root lists any folder */
#endif
        if (made) {
            PortCardCheck r = run(d);
            const char* n0 = port_card_check_notice(0);
            const std::string folder(reinterpret_cast<const char*>(fs::path(d).make_preferred().u8string().c_str()));
            check(r.folder_error == 1 && r.loaded == 0 && r.moved == 0 && aurora_view(d).mount != 0,
                  "an unlistable folder: Aurora cannot mount it, reported as a whole-card cause");
            check(n0 != nullptr && port_card_check_notice(1) == nullptr && std::strstr(n0, "cannot be listed (") != nullptr &&
                      std::strstr(n0, folder.c_str()) != nullptr,
                  "an unlistable folder: one notice naming the folder and the reason");
#ifndef _WIN32
            chmod(d.c_str(), 0700);
#endif
            check(!has(d / "_unreadable"), "an unlistable folder: nothing made in it");
            fs::remove(d, e2);
        } else {
            printf("[selftest] card: the unlistable folder case was skipped (cannot make one here)\n");
        }
    }
    { /* no folder: nothing to do */
        PortCardCheck r = run(g_root / "missing");
        check(r.loaded == 0 && r.moved == 0 && r.folder_error == 0 && !has(g_root / "missing"), "no card folder: nothing made, nothing moved");
    }
    { /* the start-up conversion of an older save (port/docs/monster-limit.md 6.4): a version 2 file of three blocks */
        fs::path d = fresh("migrate");
        std::vector<unsigned char> v2 = save();
        const uint16_t key = 0x4C6B; /* the checksum of an all-zero payload: 0 XOR the key */
        uint16_t version = 2;
        char backup[600];

        v2[0x40 + 0x4400 + 0x10] = 7; /* some data: a skill card slot */
        v2[0x40 + 0x4400 + 0x11] = 7; /* (a halfword of two equal bytes keeps the checksum endian-neutral) */
        std::memcpy(&v2[0x40 + 0x4200], &key, 2);
        std::memcpy(&v2[0x40 + 0x4202], &version, 2);
        {
            uint16_t sum = 0, h;
            for (size_t i = 0; i < 0x19A0; i += 2) {
                std::memcpy(&h, &v2[0x40 + 0x4400 + i], 2);
                sum ^= h;
            }
            sum ^= key;
            std::memcpy(&v2[0x40 + 0x4200], &sum, 2);
        }
        put(d / kSave, v2);
        const auto s = d.u8string();
        const char* folder = reinterpret_cast<const char*>(s.c_str());
        const int r1 = port_card_migrate_save(folder, 0, backup, (int)sizeof(backup));
        const std::vector<unsigned char> now = get(d / kSave);
        const fs::path b = d / "_backup" / "A4-GYFE-Yu_Gi_Oh_FK.v2.gci";
        check(r1 == 1 && has(b) && get(b) == v2 && std::string(backup).find("_backup") != std::string::npos,
              "migration: a version 2 save is copied to _backup/A4-GYFE-Yu_Gi_Oh_FK.v2.gci with its bytes unchanged");
        uint16_t nv = 0;
        if (now.size() > 0x40 + 0x4204) {
            std::memcpy(&nv, &now[0x40 + 0x4202], 2);
        }
        check(now.size() == 0x40 + 37 * 0x2000 && now[0x38] == 0 && now[0x39] == 37 && nv == 3 && std::memcmp(now.data(), v2.data(), 0x38) == 0 &&
                  !has(d / "A4-GYFE-Yu_Gi_Oh_FK.tmp"),
              "migration: the save becomes a version 3 file of 37 blocks (GCI header kept, block count 37), no temporary file left");
        check(aurora_view(d).usable() && aurora_view(d).open == 0 && run(d).moved == 0,
              "migration: Aurora mounts the converted card and opens the save; the unreadable-file check keeps it");
        check(port_card_migrate_save(folder, 0, nullptr, 0) == 0 && get(d / kSave) == now, "migration: a second start leaves the converted file alone");
        /* a damaged older save is left as it is, without a backup */
        fs::path d2 = fresh("migrate_bad");
        v2[0x40 + 0x4400 + 0x20] ^= 1;
        put(d2 / kSave, v2);
        const auto s2 = d2.u8string();
        check(port_card_migrate_save(reinterpret_cast<const char*>(s2.c_str()), 0, nullptr, 0) == -1 && get(d2 / kSave) == v2 && !has(d2 / "_backup"),
              "migration: a version 2 save whose checksum fails is left as it is (the game reports it damaged), no backup made");
        /* a second conversion never overwrites the first backup */
        put(d / kSave, get(b));
        check(port_card_migrate_save(folder, 0, nullptr, 0) == 1 && has(d / "_backup" / "A4-GYFE-Yu_Gi_Oh_FK.v2 (2).gci") && get(b) == get(d / "_backup" / "A4-GYFE-Yu_Gi_Oh_FK.v2 (2).gci"),
              "migration: a later conversion keeps the earlier backup and numbers its own (v2 (2).gci)");
    }

    fs::remove_all(g_root, ec);
    return failures;
}
