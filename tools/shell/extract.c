#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "extract.h"
#include "unshield/libunshield.h"

#define SECTOR_DATA_SIZE 2048

static const char *kCabFiles[] = {"data1.cab", "data1.hdr", "data2.cab"};
static const char *kGroups[] = {"NASCAR", "Registered NASCAR", "GTShare", "MatchMaker"};

static void set_err(wchar_t *err, int cap, const wchar_t *fmt, ...)
{
    va_list ap;
    if (!err || cap <= 0) return;
    va_start(ap, fmt);
    _vsnwprintf(err, cap, fmt, ap);
    va_end(ap);
    err[cap - 1] = 0;
}

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int has_ext_i(const wchar_t *path, const wchar_t *ext)
{
    const wchar_t *dot = wcsrchr(path, L'.');
    return dot && _wcsicmp(dot, ext) == 0;
}

static int resolve_cue(const wchar_t *cue_path, wchar_t *bin_out, int cap)
{
    FILE *f = _wfopen(cue_path, L"rb");
    char line[512];
    int ok = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (_strnicmp(p, "FILE", 4) == 0 && (p[4] == ' ' || p[4] == '\t')) {
            char *q1 = strchr(p + 4, '"');
            char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
            if (q1 && q2 && q2 > q1 + 1) {
                wchar_t wname[MAX_PATH], dir[MAX_PATH];
                const wchar_t *slash;
                *q2 = 0;
                MultiByteToWideChar(CP_ACP, 0, q1 + 1, -1, wname, MAX_PATH);
                lstrcpynW(dir, cue_path, MAX_PATH);
                slash = wcsrchr(dir, L'\\');
                if (slash) dir[slash - dir] = 0;
                _snwprintf(bin_out, cap, L"%ls\\%ls", dir, wname);
                bin_out[cap - 1] = 0;
                ok = GetFileAttributesW(bin_out) != INVALID_FILE_ATTRIBUTES;
                break;
            }
        }
    }
    fclose(f);
    return ok;
}

static int detect_iso_layout(FILE *f, int *sector_size, int *data_offset)
{
    static const int layouts[][2] = {
        {2048, 0},   /* plain .iso */
        {2336, 8},   /* raw MODE2/2336 .bin */
        {2352, 16},  /* raw MODE1/2352 .bin */
        {2352, 24},  /* raw MODE2/2352 Form 1 .bin */
    };
    int i;
    for (i = 0; i < 4; i++) {
        uint8_t pvd[8];
        __int64 off = (__int64)16 * layouts[i][0] + layouts[i][1];
        if (_fseeki64(f, off, SEEK_SET) != 0) continue;
        if (fread(pvd, 1, 8, f) == 8 && pvd[0] == 1 && memcmp(pvd + 1, "CD001", 5) == 0) {
            *sector_size = layouts[i][0];
            *data_offset = layouts[i][1];
            return 1;
        }
    }
    return 0;
}

static int read_sectors(FILE *f, uint32_t lba, uint32_t byte_len, int sector_size, int data_offset, uint8_t *out)
{
    uint32_t rem = byte_len, sec = lba, pos = 0;
    while (rem > 0) {
        uint32_t chunk = rem < SECTOR_DATA_SIZE ? rem : SECTOR_DATA_SIZE;
        __int64 off = (__int64)sec * sector_size + data_offset;
        if (_fseeki64(f, off, SEEK_SET) != 0) return 0;
        if (fread(out + pos, 1, chunk, f) != chunk) return 0;
        pos += chunk;
        rem -= chunk;
        sec++;
    }
    return 1;
}

static int extract_cabs_from_image(const wchar_t *img_path, const wchar_t *dst_dir, wchar_t *err, int err_cap)
{
    FILE *f = _wfopen(img_path, L"rb");
    uint8_t pvd[SECTOR_DATA_SIZE];
    uint8_t *root_dir = NULL;
    uint32_t root_lba, root_len, pos = 0;
    uint32_t cab_lba[3] = {0, 0, 0}, cab_size[3] = {0, 0, 0};
    int cab_found[3] = {0, 0, 0};
    int sector_size = 0, data_offset = 0, i;

    if (!f) { set_err(err, err_cap, L"Could not open disc image."); return 0; }
    if (!detect_iso_layout(f, &sector_size, &data_offset)) {
        fclose(f);
        set_err(err, err_cap, L"Unrecognized disc image (expected ISO 9660 .bin or .iso).");
        return 0;
    }
    if (!read_sectors(f, 16, SECTOR_DATA_SIZE, sector_size, data_offset, pvd)) {
        fclose(f);
        set_err(err, err_cap, L"Could not read ISO 9660 volume descriptor.");
        return 0;
    }
    root_lba = rd_u32(pvd + 156 + 2);
    root_len = rd_u32(pvd + 156 + 10);
    if (root_len == 0 || root_len > 4 * 1024 * 1024) {
        fclose(f);
        set_err(err, err_cap, L"Invalid ISO 9660 root directory.");
        return 0;
    }
    root_dir = (uint8_t *)malloc(root_len);
    if (!root_dir || !read_sectors(f, root_lba, root_len, sector_size, data_offset, root_dir)) {
        free(root_dir);
        fclose(f);
        set_err(err, err_cap, L"Could not read ISO 9660 root directory.");
        return 0;
    }
    while (pos < root_len) {
        uint8_t rec_len = root_dir[pos];
        if (rec_len == 0) {
            pos = ((pos / SECTOR_DATA_SIZE) + 1) * SECTOR_DATA_SIZE;
            continue;
        }
        if (pos + rec_len > root_len) break;
        if (!(root_dir[pos + 25] & 2)) {
            uint8_t nlen = root_dir[pos + 32];
            char name[256];
            char *semi;
            if (pos + 33 + nlen <= root_len) {
                memcpy(name, root_dir + pos + 33, nlen);
                name[nlen] = 0;
                semi = strchr(name, ';');
                if (semi) *semi = 0;
                for (i = 0; i < 3; i++) {
                    if (_stricmp(name, kCabFiles[i]) == 0) {
                        cab_lba[i] = rd_u32(root_dir + pos + 2);
                        cab_size[i] = rd_u32(root_dir + pos + 10);
                        cab_found[i] = 1;
                    }
                }
            }
        }
        pos += rec_len;
    }
    free(root_dir);

    for (i = 0; i < 3; i++) {
        if (!cab_found[i]) {
            fclose(f);
            set_err(err, err_cap, L"Disc image is missing %hs (wrong disc?).", kCabFiles[i]);
            return 0;
        }
    }

    SHCreateDirectoryExW(NULL, dst_dir, NULL);
    for (i = 0; i < 3; i++) {
        wchar_t out_path[MAX_PATH];
        uint8_t buf[SECTOR_DATA_SIZE];
        uint32_t rem = cab_size[i], sec = cab_lba[i];
        FILE *out;
        _snwprintf(out_path, MAX_PATH, L"%ls\\%hs", dst_dir, kCabFiles[i]);
        out = _wfopen(out_path, L"wb");
        if (!out) { fclose(f); set_err(err, err_cap, L"Could not write temp cabinet file."); return 0; }
        while (rem > 0) {
            uint32_t chunk = rem < SECTOR_DATA_SIZE ? rem : SECTOR_DATA_SIZE;
            __int64 off = (__int64)sec * sector_size + data_offset;
            if (_fseeki64(f, off, SEEK_SET) != 0 || fread(buf, 1, chunk, f) != chunk || fwrite(buf, 1, chunk, out) != chunk) {
                fclose(out);
                fclose(f);
                set_err(err, err_cap, L"Failed while reading %hs from disc image.", kCabFiles[i]);
                return 0;
            }
            rem -= chunk;
            sec++;
        }
        fclose(out);
    }
    fclose(f);
    return 1;
}

static void sanitize_relpath(char *s)
{
    for (; *s; s++) {
        if (*s == '/') *s = '\\';
        else if (*s == ' ') *s = '_';
    }
}

static void extract_icons(Unshield *u, const char *out_root);

static int run_libunshield(const wchar_t *cab_dir, const wchar_t *out_dir, wchar_t *err, int err_cap)
{
    wchar_t wcab[MAX_PATH];
    char cab_path[MAX_PATH], out_root[MAX_PATH];
    Unshield *u;
    int g, idx, saved = 0;

    _snwprintf(wcab, MAX_PATH, L"%ls\\data1.cab", cab_dir);
    if (GetFileAttributesW(wcab) == INVALID_FILE_ATTRIBUTES) {
        set_err(err, err_cap, L"Selected folder does not contain data1.cab.");
        return 0;
    }
    WideCharToMultiByte(CP_ACP, 0, wcab, -1, cab_path, sizeof(cab_path), NULL, NULL);
    WideCharToMultiByte(CP_ACP, 0, out_dir, -1, out_root, sizeof(out_root), NULL, NULL);

    unshield_set_log_level(UNSHIELD_LOG_LEVEL_LOWEST);
    u = unshield_open(cab_path);
    if (!u) {
        set_err(err, err_cap, L"Could not open InstallShield cabinet (missing data1.hdr/data2.cab?).");
        return 0;
    }

    for (g = 0; g < 4; g++) {
        UnshieldFileGroup *fg = unshield_file_group_find(u, kGroups[g]);
        char gname[128];
        if (!fg) continue;
        lstrcpynA(gname, fg->name, sizeof(gname));
        sanitize_relpath(gname);

        for (idx = fg->first_file; idx <= fg->last_file; idx++) {
            const char *fname, *dname;
            char dir_rel[256] = "", dir_full[1024], file_full[1536];
            wchar_t wdir[1024];
            int did;
            if (!unshield_file_is_valid(u, idx)) continue;
            fname = unshield_file_name(u, idx);
            if (!fname || !fname[0]) continue;
            did = unshield_file_directory(u, idx);
            dname = did >= 0 ? unshield_directory_name(u, did) : NULL;
            if (dname && dname[0]) {
                lstrcpynA(dir_rel, dname, sizeof(dir_rel));
                sanitize_relpath(dir_rel);
                snprintf(dir_full, sizeof(dir_full), "%s\\%s\\%s", out_root, gname, dir_rel);
            } else {
                snprintf(dir_full, sizeof(dir_full), "%s\\%s", out_root, gname);
            }
            MultiByteToWideChar(CP_ACP, 0, dir_full, -1, wdir, 1024);
            SHCreateDirectoryExW(NULL, wdir, NULL);
            snprintf(file_full, sizeof(file_full), "%s\\%s", dir_full, fname);
            if (unshield_file_save(u, idx, file_full)) saved++;
        }
    }
    if (saved) extract_icons(u, out_root);
    unshield_close(u);
    if (saved == 0) {
        set_err(err, err_cap, L"No NASCAR Web Racing files found in that cabinet.");
        return 0;
    }
    return 1;
}

/* Rebuild a standalone .ico from the first RT_GROUP_ICON in a PE file. */
static BOOL CALLBACK first_group_icon(HMODULE m, LPCWSTR type, LPWSTR name, LONG_PTR out)
{
    (void)m; (void)type;
    *(LPCWSTR *)out = IS_INTRESOURCE(name) ? name : NULL;
    return IS_INTRESOURCE(name) ? FALSE : TRUE;
}

static int pe_icon_to_ico(const char *pe_path, const char *ico_path)
{
    HMODULE m = LoadLibraryExA(pe_path, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    LPCWSTR gid = NULL;
    HRSRC r;
    const uint8_t *grp;
    int i, n, ok = 0;
    DWORD offset;
    FILE *f;
    if (!m) return 0;
    EnumResourceNamesW(m, (LPCWSTR)RT_GROUP_ICON, first_group_icon, (LONG_PTR)&gid);
    if (!gid || !(r = FindResourceW(m, gid, (LPCWSTR)RT_GROUP_ICON)) || SizeofResource(m, r) < 6) goto done;
    grp = LockResource(LoadResource(m, r));
    n = grp[4] | grp[5] << 8;
    if (!n || SizeofResource(m, r) < (DWORD)(6 + 14 * n) || !(f = fopen(ico_path, "wb"))) goto done;
    fwrite(grp, 1, 6, f); /* ICONDIR header is identical */
    offset = 6 + 16 * n;
    for (i = 0; i < n; i++) {
        const uint8_t *e = grp + 6 + 14 * i;
        fwrite(e, 1, 12, f);          /* width..bytes-in-res */
        fwrite(&offset, 4, 1, f);     /* image offset replaces the resource id */
        offset += rd_u32(e + 8);
    }
    for (i = 0; i < n; i++) {
        const uint8_t *e = grp + 6 + 14 * i;
        HRSRC ir = FindResourceW(m, MAKEINTRESOURCEW(e[12] | e[13] << 8), (LPCWSTR)RT_ICON);
        if (!ir || SizeofResource(m, ir) != rd_u32(e + 8)) break;
        fwrite(LockResource(LoadResource(m, ir)), 1, SizeofResource(m, ir), f);
    }
    ok = i == n;
    fclose(f);
    if (!ok) DeleteFileA(ico_path);
done:
    FreeLibrary(m);
    return ok;
}

/* Window icons for the shell and host, from the disc's EA.com updater:
   icons\eacom.ico (update.exe's icon) and icons\easports.ico. Optional. */
static void extract_icons(Unshield *u, const char *out_root)
{
    UnshieldFileGroup *fg = unshield_file_group_find(u, "Update");
    char dir[MAX_PATH + 8], tmp[MAX_PATH + 32], ico[MAX_PATH + 32];
    int idx;
    if (!fg) return;
    snprintf(dir, sizeof(dir), "%s\\icons", out_root);
    CreateDirectoryA(dir, NULL);
    for (idx = fg->first_file; idx <= fg->last_file; idx++) {
        const char *fname;
        if (!unshield_file_is_valid(u, idx) || !(fname = unshield_file_name(u, idx))) continue;
        if (lstrcmpiA(fname, "EA SPORTS.ico") == 0) {
            snprintf(ico, sizeof(ico), "%s\\easports.ico", dir);
            unshield_file_save(u, idx, ico);
        } else if (lstrcmpiA(fname, "update.exe") == 0) {
            snprintf(tmp, sizeof(tmp), "%s\\update.exe.tmp", dir);
            snprintf(ico, sizeof(ico), "%s\\eacom.ico", dir);
            if (unshield_file_save(u, idx, tmp)) pe_icon_to_ico(tmp, ico);
            DeleteFileA(tmp);
        }
    }
}

static void remove_temp_cabs(const wchar_t *dir)
{
    int i;
    for (i = 0; i < 3; i++) {
        wchar_t p[MAX_PATH];
        _snwprintf(p, MAX_PATH, L"%ls\\%hs", dir, kCabFiles[i]);
        DeleteFileW(p);
    }
    RemoveDirectoryW(dir);
}

int extract_nwr_disc(const wchar_t *src_path, const wchar_t *out_dir, wchar_t *err, int err_cap)
{
    DWORD attr = GetFileAttributesW(src_path);
    wchar_t check_dll[MAX_PATH], check_drv[MAX_PATH];
    int ok = 0;

    if (attr == INVALID_FILE_ATTRIBUTES) {
        set_err(err, err_cap, L"Selected file or folder does not exist.");
        return 0;
    }

    if (attr & FILE_ATTRIBUTE_DIRECTORY) {
        ok = run_libunshield(src_path, out_dir, err, err_cap);
    } else if (has_ext_i(src_path, L".cab") || has_ext_i(src_path, L".hdr")) {
        wchar_t dir[MAX_PATH], *slash;
        lstrcpynW(dir, src_path, MAX_PATH);
        slash = wcsrchr(dir, L'\\');
        if (slash) *slash = 0;
        ok = run_libunshield(dir, out_dir, err, err_cap);
    } else {
        wchar_t img[MAX_PATH], tmp_base[MAX_PATH], tmp_dir[MAX_PATH];
        lstrcpynW(img, src_path, MAX_PATH);
        if (has_ext_i(src_path, L".cue")) {
            if (!resolve_cue(src_path, img, MAX_PATH)) {
                set_err(err, err_cap, L"Could not find the .bin file referenced by that .cue.");
                return 0;
            }
        }
        GetTempPathW(MAX_PATH, tmp_base);
        _snwprintf(tmp_dir, MAX_PATH, L"%lsnwr-cab-%lu", tmp_base, (unsigned long)GetCurrentProcessId());
        if (extract_cabs_from_image(img, tmp_dir, err, err_cap))
            ok = run_libunshield(tmp_dir, out_dir, err, err_cap);
        remove_temp_cabs(tmp_dir);
    }

    if (!ok) return 0;

    _snwprintf(check_dll, MAX_PATH, L"%ls\\Registered_NASCAR\\NASCARHiQ\\eanascrx.dll", out_dir);
    _snwprintf(check_drv, MAX_PATH, L"%ls\\NASCAR\\NASCARHiQ\\data\\drivers.txt", out_dir);
    if (GetFileAttributesW(check_dll) == INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW(check_drv) == INVALID_FILE_ATTRIBUTES) {
        set_err(err, err_cap, L"Extraction finished, but expected NASCAR Web Racing files were not found.");
        return 0;
    }
    return 1;
}
