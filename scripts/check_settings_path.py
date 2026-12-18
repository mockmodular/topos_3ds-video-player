"""Exercise first boot and settings read failures with a mock SD card."""
import pathlib
import subprocess
import tempfile

from check_y2r_frame_ref import ROOT, function


MOCK = r'''
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "system/topos_setting.h"
#include "system/util/err_types.h"
#include "system/util/file.h"

typedef int FS_Archive;
#define FS_RESULT_ALREADY_EXISTS 0xC82044BEu
#define fsMakePath(type, path) (path)
#define FS_ATTRIBUTE_DIRECTORY 1
static int dirs, calls, writes, blocked;
static uint32_t read_error;
static char disk[512];

static uint32_t FSUSER_CreateDirectory(FS_Archive archive, uint16_t* path, int attr)
{
    const char* expected[] = { "/3ds", "/3ds/topos" };
    assert(archive == 1 && attr == 1 && calls < 2);
    const char* s = expected[calls++];
    while (*s) assert(*path++ == *s++);
    assert(*path == 0);
    if (blocked) return DEF_ERR_OTHER;
    if (dirs >= calls) return FS_RESULT_ALREADY_EXISTS;
    dirs++;
    return DEF_SUCCESS;
}
'''

TEST = r'''
uint32_t Util_file_load_from_file(const char* file, const char* dir, uint8_t** out,
                                 uint32_t limit, uint64_t off, uint32_t* size)
{
    assert(!strcmp(file, "topos_setting.txt") && !strcmp(dir, "/3ds/topos/"));
    if (read_error) return read_error;
    assert(!off && strlen(disk) < limit);
    *size = strlen(disk);
    *out = memcpy(malloc(*size + 1), disk, *size + 1);
    return DEF_SUCCESS;
}

uint32_t Util_file_save_to_file(const char* file, const char* dir, const uint8_t* in,
                               uint32_t size, bool replace)
{
    uint16_t path[32];
    assert(!strcmp(file, "topos_setting.txt") && replace && size < sizeof(disk));
    assert(strlen(dir) < 32);
    for (size_t i = 0; i <= strlen(dir); i++) path[i] = dir[i];
    calls = 0;
    uint32_t rc = Util_file_ensure_directories(1, path);
    for (size_t i = 0; i <= strlen(dir); i++) assert(path[i] == dir[i]);
    if (rc) return rc;
    assert(calls == 2 && dirs == 2);
    memcpy(disk, in, size);
    disk[size] = 0;
    writes++;
    return DEF_SUCCESS;
}

int main(void)
{
    Topos_md_bundle b = {0};
    for (int existing = 0; existing <= 2; existing++) {
        dirs = existing;
        disk[0] = 0;
        read_error = existing == 2 ? DEF_SUCCESS : DEF_ERR_FILE_NOT_FOUND;
        assert(!Topos_md_read_bundle(&b) && b.fake_model == 255);
        assert(writes == existing + 1 && strstr(disk, "## vid_settings\n"));
    }
    read_error = DEF_SUCCESS;
    assert(!Topos_md_write_bundle("menu", 4, "video", 5, 1));
    assert(!Topos_md_read_bundle(&b) && b.fake_model == 1);
    assert(!strcmp(b.sem_text, "menu") && !strcmp(b.vid_text, "video"));
    strcpy(disk, "## vid_settings\nvideo\n## sem_settings\nmenu\n");
    assert(Topos_md_read_bundle(&b) == DEF_ERR_OTHER && writes == 4);
    assert(!b.sem_text && !b.vid_text && b.fake_model == 255);
    read_error = DEF_ERR_OUT_OF_MEMORY;
    assert(Topos_md_read_bundle(&b) == read_error && writes == 4);
    blocked = 1;
    read_error = DEF_ERR_FILE_NOT_FOUND;
    assert(Topos_md_read_bundle(&b) == DEF_ERR_OTHER && calls == 1 && writes == 4);
    Topos_md_bundle_free(&b);
    return 0;
}
'''


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="topos-settings-") as temp:
        source = pathlib.Path(temp) / "check.c"
        exe = source.with_suffix(".exe")
        helper = function("source/system/util/file.c", "Util_file_ensure_directories")
        source.write_text(MOCK + helper + TEST, encoding="utf-8")
        subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-I", ROOT / "include",
                        source, ROOT / "source/system/topos_setting.c",
                        ROOT / "source/system/util/str.c", "-o", exe], check=True)
        subprocess.run([exe], check=True)
        print("Settings path and read error checks passed.")
