#include <windows.h>
#include <cstdio>
#include <string>

#include "reaper_plugin.h"
#define REAPERAPI_IMPLEMENT
#include "reaper_plugin_functions.h"

static HINSTANCE g_hInst = nullptr;
static int g_cmd_id = 0;

static void LogMsg(const char* msg)
{
    char appdata[MAX_PATH] = {0};
    char path[MAX_PATH] = {0};
    if (GetEnvironmentVariableA("APPDATA", appdata, MAX_PATH) > 0) {
        sprintf_s(path, "%s\\REAPER\\gp_measuredrag.log", appdata);
    } else {
        strcpy_s(path, "C:\\gp_measuredrag.log");
    }
    FILE* f = nullptr;
    fopen_s(&f, path, "a");
    if (f) {
        fprintf(f, "%s\n", msg);
        fclose(f);
    }
}

static void ShowTestWindow()
{
    MessageBoxW(nullptr,
                L"GP-MeasureDrag C++ extension is loaded.\n\n"
                L"下一步会在这里打开真正的面板。",
                L"GP-MeasureDrag", MB_OK | MB_ICONINFORMATION);
}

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
    0,
    "GP_MEASUREDRAG_TOGGLE",
    "GP: Toggle MeasureDrag",
    nullptr
};

extern "C" REAPER_PLUGIN_DLL_EXPORT int ReaperPluginEntry(
    REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec)
{
    LogMsg("--- entry called ---");

    if (!rec) {
        LogMsg("FAIL: rec is null");
        return 0;
    }
    LogMsg(("rec->caller_version = " + std::to_string(rec->caller_version)).c_str());
    LogMsg(("REAPER_PLUGIN_VERSION = " + std::to_string(REAPER_PLUGIN_VERSION)).c_str());

    if (rec->caller_version != REAPER_PLUGIN_VERSION) {
        LogMsg("FAIL: caller_version mismatch");
        return 0;
    }

    // NOTE: REAPERAPI_LoadAPI returns 0 on SUCCESS, and the number of
    // functions it could not resolve otherwise.
    {
        int failcnt = REAPERAPI_LoadAPI(rec->GetFunc);
        LogMsg(("REAPERAPI_LoadAPI failures = " + std::to_string(failcnt)).c_str());
        if (failcnt != 0) {
            LogMsg("WARN: some APIs were not resolved, continuing anyway");
        }
    }
    LogMsg("OK: API loaded");

    // Sanity check the handful of core APIs we truly depend on.
    if (!CountTracks || !GetTrack) {
        LogMsg("FAIL: core API pointers are null");
        return 0;
    }
    LogMsg("OK: core API present");

    g_hInst = hInstance;

    g_cmd_id = rec->Register("custom_action", &g_action);
    LogMsg(("custom_action returned = " + std::to_string(g_cmd_id)).c_str());
    if (!g_cmd_id) {
        LogMsg("FAIL: custom_action register");
        return 0;
    }

    rec->Register("hookcommand2", (void*)HookCommand2);
    rec->Register("hookcommand", (void*)HookCommand);

    LogMsg("OK: init done");
    return 1;
}
