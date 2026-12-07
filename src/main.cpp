#include <windows.h>

#include "reaper_plugin.h"
#define REAPERAPI_IMPLEMENT
#include "reaper_plugin_functions.h"

static HINSTANCE g_hInst = nullptr;
static int g_cmd_id = 0;

static void ShowTestWindow()
{
    MessageBoxW(nullptr,
                L"GP-MeasureDrag C++ extension is loaded.\n\n"
                L"下一步会在这里打开真正的面板。",
                L"GP-MeasureDrag", MB_OK | MB_ICONINFORMATION);
}

static bool HookCommand(int command, int flag)
{
    if (command == g_cmd_id) {
        ShowTestWindow();
        return true;
    }
    return false;
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRY(
    REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec)
{
    if (!rec)
        return 0;
    if (rec->caller_version != REAPER_PLUGIN_VERSION)
        return 0;
    if (!REAPERAPI_LoadAPI(rec->GetFunc))
        return 0;

    g_hInst = hInstance;

    g_cmd_id = rec->Register("command_id", (void*)"GP_MEASUREDRAG_TOGGLE");
    if (!g_cmd_id)
        return 0;

    rec->Register("hookcommand", (void*)HookCommand);

    static custom_action_register_t action = {
        0, "GP_MEASUREDRAG_TOGGLE", "GP: Toggle MeasureDrag", nullptr
    };
    rec->Register("custom_action", &action);

    return 1;
}
