/* rad_win32_delayhook.c -- compiled into every plugin DLL.
 *
 * A plugin imports the engine's C ABI from "radhost.exe", a module that does not exist: the
 * import is a delay-load, and this hook answers it with the executable that loaded the plugin
 * (radiance.exe, rad-kbench.exe, a test). That is the binding a .so gets from the dynamic linker.
 */
#include <windows.h>
#include <delayimp.h>
#include <string.h>

static FARPROC WINAPI rad_delay_hook(unsigned notify, PDelayLoadInfo info) {
    if (notify == dliNotePreLoadLibrary && info && info->szDll && _stricmp(info->szDll, "radhost.exe") == 0)
        return (FARPROC)GetModuleHandleA(NULL);
    return NULL;
}
const PfnDliHook __pfnDliNotifyHook2 = rad_delay_hook;
