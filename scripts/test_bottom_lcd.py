"""Run the production bottom-LCD controller with a fake clock and hardware.

Requires a host gcc on PATH; no 3DS hardware or ARM emulation is needed.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = (ROOT / "source/system/sem.c").read_text(encoding="utf-8")


def function(signature):
    start = SOURCE.index(signature)
    body = SOURCE.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (SOURCE[end] == "{") - (SOURCE[end] == "}")
        end += 1
    return SOURCE[start:end]


PREAMBLE = r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define SYSCLOCK_ARM11 268123480u
#define DEF_SUCCESS 0
#define DEF_LOG_RESULT(...) ((void)0)
#define DEF_SEM_SCREEN_MODE_MAX 3
#define DEF_SEM_SCREEN_MODE_AUTO 0
typedef enum { APTHOOK_ONRESTORE, APTHOOK_ONWAKEUP, APTHOOK_ONSUSPEND } APT_HookType;
typedef struct { bool is_bottom_lcd_on; unsigned screen_mode; bool is_eco; } Sem_config;
static Sem_config sem_config;
static bool sem_already_init = true;
static uint64_t sem_bottom_idle_tick;
static uint32_t sem_backlight_resync;
static bool sem_backlight_known, sem_backlight_applied, sem_backlight_attempted;
static bool sem_backlight_attempt_target;
static uint64_t sem_backlight_retry_tick;
static int sem_config_state_mutex, lock_depth, calls;
static uint64_t clock_tick;
static uint32_t hardware_result;
static bool hardware_on;
static uint64_t svcGetSystemTick(void) { return clock_tick; }
static void Util_sync_lock(int *m, uint64_t t) {
    (void)m; (void)t; assert(lock_depth == 0); ++lock_depth;
}
static void Util_sync_unlock(int *m) { (void)m; assert(lock_depth == 1); --lock_depth; }
static void Draw_set_refresh_needed(bool v) { (void)v; }
static uint32_t Util_hw_config_set_screen_state(bool top, bool bottom, bool on) {
    assert(!top && bottom); assert(lock_depth == 0); ++calls;
    if(!hardware_result) hardware_on = on;
    return hardware_result;
}
static void advance_ms(unsigned ms) { clock_tick += (uint64_t)SYSCLOCK_ARM11 * ms / 1000; }
"""

TESTS = r"""
int main(void) {
    /* Startup, idle frames, Select off/on: only changes reach hardware. */
    Sem_set_bottom_lcd(true);
    assert(!Sem_update_bottom_lcd(false) && calls == 1 && hardware_on);
    for(int i = 0; i < 1000; ++i) Sem_update_bottom_lcd(false);
    assert(calls == 1);
    Sem_toggle_bottom_lcd(); Sem_update_bottom_lcd(false);
    assert(calls == 2 && !hardware_on);
    Sem_toggle_bottom_lcd(); Sem_update_bottom_lcd(true);
    assert(calls == 3 && hardware_on);

    /* Exactly five elapsed seconds, independent of iteration count. */
    advance_ms(4999); assert(!Sem_update_bottom_lcd(true) && hardware_on);
    clock_tick = sem_bottom_idle_tick + (uint64_t)SYSCLOCK_ARM11 * 5;
    assert(Sem_update_bottom_lcd(true) && !hardware_on && calls == 4);
    assert(!Sem_update_bottom_lcd(true) && calls == 4);

    /* Touch wake and effective input reset the full five-second deadline. */
    Sem_set_bottom_lcd(true); Sem_update_bottom_lcd(true);
    advance_ms(4000); Sem_reset_bottom_lcd_idle_timer();
    advance_ms(4000); assert(!Sem_update_bottom_lcd(true) && hardware_on);
    clock_tick = sem_bottom_idle_tick + (uint64_t)SYSCLOCK_ARM11 * 5;
    assert(Sem_update_bottom_lcd(true) && !hardware_on);

    /* Disabled / outside Player: no timeout and no stale elapsed deadline. */
    Sem_set_bottom_lcd(true); Sem_update_bottom_lcd(false);
    advance_ms(60000); assert(!Sem_update_bottom_lcd(false) && hardware_on);
    advance_ms(100); assert(!Sem_update_bottom_lcd(true) && hardware_on);

    /* A stale settings read must not revert a more recent screen decision. */
    Sem_config stale = sem_config;
    Sem_toggle_bottom_lcd(); stale.is_eco = true; Sem_set_config(&stale);
    assert(!sem_config.is_bottom_lcd_on && sem_config.is_eco);
    Sem_update_bottom_lcd(false);

    /* Failures retry once a second; a changed target bypasses the delay. */
    hardware_result = 1; Sem_set_bottom_lcd(true);
    int before = calls; Sem_update_bottom_lcd(false); assert(calls == before + 1);
    advance_ms(999); Sem_update_bottom_lcd(false); assert(calls == before + 1);
    clock_tick = sem_backlight_retry_tick + SYSCLOCK_ARM11;
    Sem_update_bottom_lcd(false); assert(calls == before + 2);
    Sem_set_bottom_lcd(false); Sem_update_bottom_lcd(false); assert(calls == before + 3);
    hardware_result = 0;
    clock_tick = sem_backlight_retry_tick + SYSCLOCK_ARM11;
    Sem_update_bottom_lcd(false); assert(!hardware_on && sem_backlight_known);

    /* System resume reapplies unchanged targets and restarts idle time. */
    Sem_set_bottom_lcd(true); Sem_update_bottom_lcd(true);
    advance_ms(60000); before = calls;
    Sem_apt_callback(APTHOOK_ONRESTORE, NULL);
    assert(!Sem_update_bottom_lcd(true) && hardware_on && calls == before + 1);
    Sem_apt_callback(APTHOOK_ONWAKEUP, NULL);
    assert(!Sem_update_bottom_lcd(true) && calls == before + 2);
    Sem_set_bottom_lcd(false); Sem_update_bottom_lcd(false); before = calls;
    hardware_on = true; Sem_apt_callback(APTHOOK_ONRESTORE, NULL);
    Sem_update_bottom_lcd(false); assert(!hardware_on && calls == before + 1);
    puts("bottom LCD: all regression checks passed");
}
"""

functions = "\n".join(function(signature) for signature in (
    "static void Sem_apt_callback(",
    "void Sem_reset_bottom_lcd_idle_timer(",
    "void Sem_set_bottom_lcd(",
    "void Sem_toggle_bottom_lcd(",
    "bool Sem_update_bottom_lcd(",
    "void Sem_set_config(",
))
with tempfile.TemporaryDirectory(prefix="topos-bottom-lcd-") as temp:
    source = Path(temp) / "test.c"
    executable = Path(temp) / "test.exe"
    source.write_text(PREAMBLE + functions + TESTS, encoding="utf-8")
    subprocess.run([shutil.which("gcc") or "gcc", "-std=c99", "-Wall", "-Wextra",
                    "-Werror", str(source), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
