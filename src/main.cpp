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

// custom_action 注册的 action 用 hookcommand2 回调
// bool onAction(KbdSectionInfo *sec, int command, int val, int val2, int relmode, HWND hwnd)
static bool HookCommand2(KbdSectionInfo* sec, int command, int val, int val2,
                         int relmode, HWND hwnd)
{
    if (command == g_cmd_id) {
        ShowTestWindow();
        return true;
    }
    return false;
}

static bool HookCommand(int command, int flag)
{
    if (command == g_cmd_id) {
        ShowTestWindow();
        return true;
    }
    return false;
}

static custom_action_register_t g_action = {
    0,                                  // main section
    "GP_MEASUREDRAG_TOGGLE",            // unique id
    "GP: Toggle MeasureDrag",           // action list name
    nullptr
};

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

    g_cmd_id = rec->Register("custom_action", &g_action);
    if (!g_cmd_id)
        return 0;

    rec->Register("hookcommand2", (void*)HookCommand2);
    rec->Register("hookcommand", (void*)HookCommand);

    return 1;
}
