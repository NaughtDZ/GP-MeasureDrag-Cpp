// ============================================================================
//  GP-MeasureDrag  --  REAPER extension (C++)
//
//  Drag a bar line and let REAPER re-solve the tempo, Guitar Pro 8 style.
//
//  Core semantic: dragging a bar line changes ONLY bar positions and tempo.
//  MIDI note positions/durations and marker positions stay put in time.
//  You are moving the grid to match the music, not dragging the music.
//
//  Build:  build.bat   (MSVC, /utf-8 required for the CJK strings)
// ============================================================================

#define NOMINMAX
#include <windows.h>
#include <windowsx.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <cmath>
#include <climits>
#include <unordered_map>

#include "reaper_plugin.h"
#define REAPERAPI_IMPLEMENT
#include "reaper_plugin_functions.h"

// ============================================================================
//  Logging
// ============================================================================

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

static std::string W2A(const wchar_t* w)
{
    if (!w) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

static BOOL CALLBACK DumpEnumProc(HWND h, LPARAM lp)
{
    int depth = (int)lp;
    wchar_t cls[256] = {0};
    GetClassNameW(h, cls, 255);
    RECT rc = {0};
    GetWindowRect(h, &rc);
    char b[600];
    sprintf_s(b, "%*sHWND=%p cls='%s' rect=(%d,%d,%d,%d) vis=%d en=%d",
              depth * 2, "", (void*)h, W2A(cls).c_str(),
              (int)rc.left, (int)rc.top, (int)rc.right, (int)rc.bottom,
              IsWindowVisible(h) ? 1 : 0, IsWindowEnabled(h) ? 1 : 0);
    LogMsg(b);
    if (depth < 5) EnumChildWindows(h, DumpEnumProc, depth + 1);
    return TRUE;
}

static void DumpWindowTree()
{
    HWND main = GetMainHwnd();
    LogMsg("--- window tree dump ---");
    char b[256];
    wchar_t cls[256] = {0};
    if (main) GetClassNameW(main, cls, 255);
    sprintf_s(b, "mainHWND=%p cls='%s'", (void*)main, W2A(cls).c_str());
    LogMsg(b);
    if (main) {
        EnumChildWindows(main, DumpEnumProc, 1);
    }
    LogMsg("--- end window tree ---");
}

// ============================================================================
//  Theme
// ============================================================================

static const COLORREF COL_BG       = RGB(24, 25, 28);
static const COLORREF COL_RULER    = RGB(36, 38, 44);
static const COLORREF COL_RULER_SEP= RGB(70, 74, 86);
static const COLORREF COL_BEAT     = RGB(46, 48, 56);
static const COLORREF COL_BAR      = RGB(92, 98, 112);
static const COLORREF COL_BAR_SUB  = RGB(66, 70, 82);
static const COLORREF COL_BAR_HL   = RGB(255, 170, 56);
static const COLORREF COL_TEXT     = RGB(214, 218, 226);
static const COLORREF COL_TEXT_DIM = RGB(124, 130, 144);
static const COLORREF COL_MARKER   = RGB(120, 200, 255);
static const COLORREF COL_EDITCUR  = RGB(255, 220, 80);
static const COLORREF COL_PLAYCUR  = RGB(90, 230, 200);
static const COLORREF COL_NOTE     = RGB(126, 200, 255);
static const COLORREF COL_NOTE_SEL = RGB(255, 200, 90);
static const COLORREF COL_WAVE     = RGB(92, 168, 226);
static const COLORREF COL_TRACKBG  = RGB(29, 31, 36);
static const COLORREF COL_GRIDTXT  = RGB(150, 156, 170);
static const COLORREF COL_GRID_DIM = RGB(40, 42, 49);
static const COLORREF COL_HANDLE   = RGB(255, 220, 80);

static const int HBAR_H   = 28;               // cursor-handle strip, ABOVE the ruler
static const int RULER_H  = 48;               // bar-number ruler strip
static const int INFO_H   = 34;               // bottom info strip
static const int RULER_TOP = HBAR_H;
static const int RULER_BOT = HBAR_H + RULER_H;

// ============================================================================
//  State
// ============================================================================

struct TempoPt {
    double time = 0.0;    // project time (seconds)
    double bpm  = 120.0;
    double qn   = 0.0;    // quarter-note position of this marker
    int    num  = 4;
    int    den  = 4;
    int    measure = 1;   // 1-based bar this marker acts from
};

struct AfterMarker {
    double qn  = 0.0;
    double bpm = 120.0;
    int    num = 4;
    int    den = 4;
};

struct App {
    double t0   = 0.0;    // view start (seconds)
    double span = 16.0;   // view length (seconds)

    // bar-line drag
    bool   dragging_bar = false;
    int    drag_measure = 0;      // 1-based measure whose START line is dragged
    double drag_orig_t  = 0.0;    // that line's time before the drag
    double drag_target  = 0.0;
    double drag_qn      = 0.0;    // QN of the dragged measure start (invariant)

    // segment STRICTLY BEFORE the dragged bar (this is what gets re-timed)
    int    drag_seg_idx  = -1;
    double drag_seg_time = 0.0;
    double drag_seg_qn   = 0.0;
    int    drag_num      = 4;
    int    drag_den      = 4;
    double drag_bpm_seg  = 120.0;

    // the anchor marker sitting ON the dragged bar; it moves with the drag
    double drag_anchor_t = 0.0;

    // tempo markers that used to follow the dragged bar, by musical position
    std::vector<AfterMarker> after;

    // cursor drag
    bool   dragging_cursor = false;
    double cursor_t = 0.0;

    int    sel_measure = 0;       // 1-based, highlighted bar
    double hover_t = -1.0;
    bool   playing = false;

    bool   panning     = false;
    int    pan_start_x = 0;
    double pan_start_t0= 0.0;

    bool   dirty_undo = false;

    int    mode = 0;   // 0 = 对音符, 1 = 对音频

    HFONT  font      = nullptr;
    HFONT  font_big  = nullptr;
    HFONT  font_small= nullptr;
};
static App A;

// 0 = 对音符: the grid/BPM move, MIDI notes keep their wall-clock position.
//              Use to fit the bar lines onto tempo-less MIDI.
// 1 = 对音频: MIDI follows the new tempo, audio and markers stay put.
//              Use to stretch MIDI onto a fixed audio reference.
enum { MODE_NOTE = 0, MODE_AUDIO = 1 };

struct NoteSnap {
    MediaItem_Take* take  = nullptr;
    MediaTrack*     track = nullptr;
    int    idx      = 0;
    int    pitch    = 60;
    bool   sel      = false;
    double startSec = 0.0;
    double endSec   = 0.0;
    double startPpq = 0.0;   // PPQ before the drag; the key into the event buffer
    double endPpq   = 0.0;
};
static std::vector<NoteSnap> g_noteSnap;

// Sticky snap state: once the dragged bar line locks onto something it stays
// locked until the pointer moves far enough away, so the snap does not flicker
// in and out under the cursor.
static int         g_snapKind = 0;      // 0=none 1=note 2=marker 3=grid
static double      g_snapT    = 0.0;
static int         g_snapX    = -10000;
static const char* g_snapWhat = "";

static HINSTANCE g_hInst  = nullptr;
static HWND      g_hwnd   = nullptr;
static int       g_cmd_id = 0;
static int       g_cmd_id_panel = 0;
static bool      g_visible= false;

// ============================================================================
//  Tempo map helpers
// ============================================================================

static std::vector<TempoPt> GetTempoMap()
{
    std::vector<TempoPt> v;
    int n = CountTempoTimeSigMarkers(nullptr);
    for (int i = 0; i < n; ++i) {
        double time = 0.0, bpm = 0.0, beatpos = 0.0;
        int mp = 0, num = 0, den = 0;
        bool lin = false;
        if (!GetTempoTimeSigMarker(nullptr, i, &time, &mp, &beatpos, &bpm, &num, &den, &lin))
            continue;
        if (num <= 0) num = 4;
        if (den <= 0) den = 4;
        if (bpm <= 0.0) bpm = 120.0;

        TempoPt p;
        p.time = time;
        p.bpm  = bpm;
        p.num  = num;
        p.den  = den;
        p.qn   = TimeMap2_timeToQN(nullptr, time);

        if (mp > 0) { /* measurepos is 0-based; ignore, derive from time instead */ }
        {
            // measurepos from GetTempoTimeSigMarker is 0-based and, for a marker
            // that sits inside a bar, does not mean "start of that bar". Deriving
            // the bar index from the marker time is unambiguous.
            int m = 0, cml = 0, cden = 0;
            double fb = 0.0;
            TimeMap2_timeToBeats(nullptr, time, &m, &cml, &fb, &cden);
            p.measure = m + 1;
        }
        v.push_back(p);
    }

    // Make sure something covers the project start.
    if (v.empty() || v[0].time > 1e-6 || v[0].measure > 1) {
        int num = 4, den = 4;
        double bpm = 120.0;
        TimeMap_GetTimeSigAtTime(nullptr, 0.0, &num, &den, &bpm);
        if (num <= 0) num = 4;
        if (den <= 0) den = 4;
        if (bpm <= 0.0) bpm = 120.0;
        TempoPt p;
        p.time = 0.0;
        p.bpm  = bpm;
        p.num  = num;
        p.den  = den;
        p.measure = 1;
        p.qn   = 0.0;
        v.insert(v.begin(), p);
    }

    std::sort(v.begin(), v.end(),
              [](const TempoPt& a, const TempoPt& b) { return a.time < b.time; });
    return v;
}

// QN of the start of bar `m` (1-based).
static double QNOfMeasure(const std::vector<TempoPt>& tm, int m)
{
    int idx = 0;
    for (int i = 0; i < (int)tm.size(); ++i) {
        if (tm[i].measure <= m) idx = i;
        else break;
    }
    double qnPerBar = tm[idx].num * 4.0 / (double)tm[idx].den;
    return tm[idx].qn + (double)(m - tm[idx].measure) * qnPerBar;
}

static double MeasureStartTime(const std::vector<TempoPt>& tm, int m)
{
    return TimeMap2_QNToTime(nullptr, QNOfMeasure(tm, m));
}

// 1-based bar index containing time t.
static int MeasureAtTime(double t)
{
    int m = 0, cml = 0, cden = 0;
    double fb = 0.0;
    TimeMap2_timeToBeats(nullptr, t, &m, &cml, &fb, &cden);
    return m + 1;
}

// ============================================================================
//  View transform
// ============================================================================

static int ViewW, ViewH;

static int TimeToX(double t)
{
    if (A.span <= 0.0) return 0;
    return (int)std::lround((t - A.t0) / A.span * (double)ViewW);
}

static double XToTime(int x)
{
    return A.t0 + (double)x / (double)std::max(1, ViewW) * A.span;
}

// ============================================================================
//  Drawing helpers
// ============================================================================

static void FillRectC(HDC dc, int l, int t, int r, int b, COLORREF c)
{
    RECT rc = { l, t, r, b };
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

static void LineC(HDC dc, int x1, int y1, int x2, int y2, COLORREF c, int w = 1)
{
    HPEN pen = CreatePen(PS_SOLID, w, c);
    HGDIOBJ old = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old);
    DeleteObject(pen);
}

static void TextC(HDC dc, int x, int y, const wchar_t* s, COLORREF c, HFONT f)
{
    HGDIOBJ oldf = SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, s, (int)wcslen(s));
    SelectObject(dc, oldf);
}

static void TextCStr(HDC dc, int x, int y, const std::string& s, COLORREF c, HFONT f)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 0) return;
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
    TextC(dc, x, y, w.c_str(), c, f);
}

// ============================================================================
//  Track content
// ============================================================================

static MediaTrack* DisplayTrack()
{
    int sel = 0;
    for (int i = 0; i < CountTracks(nullptr); ++i) {
        MediaTrack* tr = GetTrack(nullptr, i);
        if (!tr) continue;
        if (GetMediaTrackInfo_Value(tr, "I_SELECTED") > 0.5) { sel = i; break; }
    }
    MediaTrack* tr = GetTrack(nullptr, sel);
    if (!tr && CountTracks(nullptr) > 0) tr = GetTrack(nullptr, 0);
    return tr;
}

// During a mode-A drag the notes must look frozen at their pre-drag wall-clock
// positions, even though the live tempo map already moved them. Draw straight
// from the snapshot so the bar lines slide under stationary notes.
static void DrawNotesFromSnapshot(HDC dc, MediaTrack* tr, int top, int bot)
{
    int h = bot - top;
    if (h < 8) return;

    int lo = 127, hi = 0;
    bool any = false;
    for (size_t i = 0; i < g_noteSnap.size(); ++i) {
        const NoteSnap& ns = g_noteSnap[i];
        if (ns.track != tr) continue;
        lo = std::min(lo, ns.pitch);
        hi = std::max(hi, ns.pitch);
        any = true;
    }
    if (!any) return;
    if (hi - lo < 11) hi = std::min(127, lo + 11);

    int rowH = std::max(2, h / std::max(1, hi - lo + 1));
    for (size_t i = 0; i < g_noteSnap.size(); ++i) {
        const NoteSnap& ns = g_noteSnap[i];
        if (ns.track != tr) continue;
        if (ns.endSec <= A.t0 || ns.startSec >= A.t0 + A.span) continue;
        int x1 = TimeToX(ns.startSec);
        int x2 = TimeToX(ns.endSec);
        if (x2 - x1 < 2) x2 = x1 + 2;
        int y = bot - (int)((double)(ns.pitch - lo) /
                            (double)std::max(1, hi - lo + 1) * (double)h) - rowH;
        FillRectC(dc, x1, y, x2, y + rowH, ns.sel ? COL_NOTE_SEL : COL_NOTE);
    }
}

static void DrawMidiContent(HDC dc, MediaTrack* tr, int top, int bot)
{
    if (A.dragging_bar && A.mode == MODE_NOTE && !g_noteSnap.empty()) {
        DrawNotesFromSnapshot(dc, tr, top, bot);
        return;
    }

    int h = bot - top;
    if (h < 8) return;

    int    lo = 127, hi = 0;
    int    nitems = CountTrackMediaItems(tr);
    bool   any = false;

    for (int i = 0; i < nitems; ++i) {
        MediaItem* it = GetTrackMediaItem(tr, i);
        MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
        if (!tk) continue;
        int notes = 0, cc = 0, sysex = 0;
        if (!MIDI_CountEvts(tk, &notes, &cc, &sysex)) continue;
        for (int k = 0; k < notes; ++k) {
            bool s = false, mu = false;
            double sp = 0.0, ep = 0.0;
            int ch = 0, pitch = 0, vel = 0;
            if (!MIDI_GetNote(tk, k, &s, &mu, &sp, &ep, &ch, &pitch, &vel)) continue;
            lo = std::min(lo, pitch);
            hi = std::max(hi, pitch);
            any = true;
        }
    }
    if (!any) return;
    if (hi - lo < 11) { hi = std::min(127, lo + 11); }

    int rowH = std::max(2, h / std::max(1, hi - lo + 1));

    for (int i = 0; i < nitems; ++i) {
        MediaItem* it = GetTrackMediaItem(tr, i);
        MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
        if (!tk) continue;
        int notes = 0, cc = 0, sysex = 0;
        if (!MIDI_CountEvts(tk, &notes, &cc, &sysex)) continue;

        for (int k = 0; k < notes; ++k) {
            bool s = false, mu = false;
            double sp = 0.0, ep = 0.0;
            int ch = 0, pitch = 0, vel = 0;
            if (!MIDI_GetNote(tk, k, &s, &mu, &sp, &ep, &ch, &pitch, &vel)) continue;

            double t1 = MIDI_GetProjTimeFromPPQPos(tk, sp);
            double t2 = MIDI_GetProjTimeFromPPQPos(tk, ep);
            if (t2 <= A.t0 || t1 >= A.t0 + A.span) continue;

            int x1 = TimeToX(t1);
            int x2 = TimeToX(t2);
            if (x2 - x1 < 2) x2 = x1 + 2;

            int y = bot - (int)((double)(pitch - lo) / (double)std::max(1, hi - lo + 1) * (double)h) - rowH;
            FillRectC(dc, x1, y, x2, y + rowH, s ? COL_NOTE_SEL : COL_NOTE);
        }
    }
}

static void DrawAudioContent(HDC dc, MediaTrack* tr, int top, int bot)
{
    int h = bot - top;
    if (h < 8) return;
    int mid = (top + bot) / 2;

    int nitems = CountTrackMediaItems(tr);
    for (int i = 0; i < nitems; ++i) {
        MediaItem* it = GetTrackMediaItem(tr, i);
        MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
        if (!tk) continue;

        double pos = GetMediaItemInfo_Value(it, "D_POSITION");
        double len = GetMediaItemInfo_Value(it, "D_LENGTH");
        if (len <= 0.0) continue;

        double s = std::max(pos, A.t0);
        double e = std::min(pos + len, A.t0 + A.span);
        if (e <= s) continue;

        int x1 = std::max(0, TimeToX(s));
        int x2 = std::min(ViewW, TimeToX(e));
        int nspc = std::max(16, x2 - x1);
        if (nspc > 4000) nspc = 4000;

        std::vector<double> buf((size_t)nspc * 2, 0.0);
        double rate = (double)nspc / std::max(1e-6, e - s);
        int ret = GetMediaItemTake_Peaks(tk, rate, s, 1, nspc, 0, buf.data());
        int cnt = ret & 0xFFFFF;
        if (cnt <= 0) continue;
        if (cnt > nspc) cnt = nspc;

        for (int k = 0; k < cnt; ++k) {
            double mx = buf[(size_t)k];
            double mn = buf[(size_t)nspc + k];
            int x = x1 + k;
            int yTop = mid - (int)(mx * (h * 0.46));
            int yBot = mid - (int)(mn * (h * 0.46));
            if (yBot <= yTop) yBot = yTop + 1;
            LineC(dc, x, yTop, x, yBot, COL_WAVE);
        }
    }
}

static bool TrackHasMidi(MediaTrack* tr)
{
    int nitems = CountTrackMediaItems(tr);
    for (int i = 0; i < nitems; ++i) {
        MediaItem* it = GetTrackMediaItem(tr, i);
        MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
        if (!tk) continue;
        int notes = 0, cc = 0, sysex = 0;
        if (MIDI_CountEvts(tk, &notes, &cc, &sysex) && notes > 0) return true;
    }
    return false;
}

// ============================================================================
//  Main paint
// ============================================================================

static void PaintPanel(HDC dc, int W, int H)
{
    ViewW = W;
    ViewH = H;

    FillRectC(dc, 0, 0, W, H, COL_BG);

    std::vector<TempoPt> tm = GetTempoMap();

    int trackTop = RULER_BOT;
    int trackBot = H - INFO_H;
    if (trackBot <= trackTop) trackBot = trackTop + 1;

    // ---------- track background ----------
    FillRectC(dc, 0, trackTop, W, trackBot, COL_TRACKBG);

    // ---------- project grid, mirroring the arrange grid ----------
    {
        double division = 0.0;
        int swingmode = 0;
        double swingamt = 0.0;
        GetSetProjectGrid(nullptr, false, &division, &swingmode, &swingamt);
        // GetSetProjectGrid reports the division in WHOLE notes (0.25 = quarter
        // note), while everything else here is in quarter notes.
        double stepQN = division * 4.0;
        if (stepQN > 1e-6 && stepQN < 16.0) {
            double q0 = TimeMap2_timeToQN(nullptr, A.t0);
            double q1 = TimeMap2_timeToQN(nullptr, A.t0 + A.span);
            double startQ = std::floor(q0 / stepQN) * stepQN;
            int guard = 0;
            for (double q = startQ; q <= q1 + stepQN && guard < 20000;
                 q += stepQN, ++guard) {
                double t = TimeMap2_QNToTime(nullptr, q);
                int x = TimeToX(t);
                if (x < 0 || x > W) continue;
                LineC(dc, x, trackTop, x, trackBot, COL_GRID_DIM);
            }
        }
    }

    // ---------- beat + bar grid ----------
    int mFirst = MeasureAtTime(A.t0) - 1;
    if (mFirst < 1) mFirst = 1;
    int mLast  = MeasureAtTime(A.t0 + A.span) + 1;
    if (mLast - mFirst > 4000) mLast = mFirst + 4000;   // defensive cap

    struct BarSpan { int m; double t; double nextT; int num; };
    std::vector<BarSpan> bars;

    for (int m = mFirst; m <= mLast; ++m) {
        double t  = MeasureStartTime(tm, m);
        double t2 = MeasureStartTime(tm, m + 1);
        if (t2 <= t) continue;
        if (t2 < A.t0 || t > A.t0 + A.span) continue;

        // time signature in force at this bar
        int idx = 0;
        for (int i = 0; i < (int)tm.size(); ++i) {
            if (tm[i].measure <= m) idx = i;
            else break;
        }
        int num = tm[idx].num;

        BarSpan bs;
        bs.m = m; bs.t = t; bs.nextT = t2; bs.num = num;
        bars.push_back(bs);

        int x = TimeToX(t);
        if (x < 0 || x > W) continue;

        // beat lines
        for (int b = 1; b < num; ++b) {
            double bt = t + (t2 - t) * (double)b / (double)num;
            int bx = TimeToX(bt);
            if (bx < 0 || bx > W) continue;
            LineC(dc, bx, trackTop, bx, trackBot, COL_BEAT);
        }

        // bar line
        LineC(dc, x, trackTop, x, trackBot, COL_BAR);
    }

    // ---------- project markers ----------
    int nmarks = 0, nregions = 0;
    CountProjectMarkers(nullptr, &nmarks, &nregions);
    int total = nmarks + nregions;
    for (int i = 0; i < total; ++i) {
        bool isrgn = false;
        double pos = 0.0, rgnend = 0.0;
        const char* name = nullptr;
        int idxnum = 0;
        int r = EnumProjectMarkers2(nullptr, i, &isrgn, &pos, &rgnend, &name, &idxnum);
        if (r <= 0) continue;
        if (pos < A.t0 || pos > A.t0 + A.span) continue;
        int x = TimeToX(pos);
        LineC(dc, x, RULER_BOT, x, trackBot, COL_MARKER);
        if (name && name[0]) {
            TextCStr(dc, x + 3, trackTop + 2, name, COL_MARKER, A.font_small);
        }
    }

    // ---------- track content ----------
    MediaTrack* tr = DisplayTrack();
    char trName[256] = {0};
    if (tr) GetTrackName(tr, trName, sizeof(trName));

    if (tr) {
        if (TrackHasMidi(tr)) DrawMidiContent(dc, tr, trackTop, trackBot);
        else                  DrawAudioContent(dc, tr, trackTop, trackBot);
    }

    // ---------- ruler ----------
    // handle strip first: it owns the top HBAR_H pixels, so grabbing a cursor
    // can never land on a bar line
    FillRectC(dc, 0, 0, W, HBAR_H, RGB(18, 19, 22));
    LineC(dc, 0, HBAR_H - 1, W, HBAR_H - 1, COL_RULER_SEP);

    FillRectC(dc, 0, RULER_TOP, W, RULER_BOT, COL_RULER);
    LineC(dc, 0, RULER_BOT - 1, W, RULER_BOT - 1, COL_RULER_SEP);

    for (size_t i = 0; i < bars.size(); ++i) {
        int x = TimeToX(bars[i].t);
        if (x < -40 || x > W) continue;
        LineC(dc, x, RULER_BOT - 10, x, RULER_BOT - 1, COL_BAR);

        wchar_t buf[32];
        swprintf_s(buf, L"%d", bars[i].m);
        TextC(dc, x + 4, RULER_TOP + 2, buf, COL_TEXT, A.font);

        // current tempo under the bar number
        int idx = 0;
        for (int k = 0; k < (int)tm.size(); ++k) {
            if (tm[k].measure <= bars[i].m) idx = k;
            else break;
        }
        wchar_t tb[32];
        swprintf_s(tb, L"%.1f", tm[idx].bpm);
        TextC(dc, x + 4, RULER_TOP + 26, tb, COL_GRIDTXT, A.font_small);
    }

    // ---------- selected / hovered bar highlight ----------
    if (A.sel_measure >= 1) {
        double t1 = MeasureStartTime(tm, A.sel_measure);
        double t2 = MeasureStartTime(tm, A.sel_measure + 1);
        int x1 = TimeToX(t1), x2 = TimeToX(t2);
        if (x2 > 0 && x1 < W) {
            LineC(dc, x1, RULER_BOT, x1, trackBot, COL_BAR_HL, 2);
            LineC(dc, x2, RULER_BOT, x2, trackBot, COL_BAR_HL, 1);
        }
    }

    // ---------- drag preview ----------
    if (A.dragging_bar) {
        int x = TimeToX(A.drag_target);
        if (g_snapKind != 0) {
            // locked onto something: bright green + a badge saying what
            LineC(dc, x, RULER_TOP, x, trackBot, RGB(120, 255, 160), 3);
            std::string badge = std::string("吸附 ") + g_snapWhat;
            RECT bgr = { x + 6, RULER_TOP + 2, x + 106, RULER_TOP + 26 };
            FillRectC(dc, bgr.left, bgr.top, bgr.right, bgr.bottom, RGB(20, 60, 35));
            TextCStr(dc, x + 10, RULER_TOP + 5, badge, RGB(120, 255, 160), A.font_small);
        } else {
            LineC(dc, x, 0, x, trackBot, COL_BAR_HL, 3);
        }
    }

    // ---------- edit cursor ----------
    double cur = GetCursorPosition();
    if (cur >= A.t0 && cur <= A.t0 + A.span) {
        int x = TimeToX(cur);
        LineC(dc, x, RULER_BOT, x, trackBot, COL_EDITCUR, 1);

        // drag handle, centred in the strip ABOVE the ruler
        POINT pts[3] = { { x - 7, 3 }, { x + 7, 3 }, { x, HBAR_H - 4 } };
        HBRUSH br = CreateSolidBrush(COL_HANDLE);
        HPEN pen = CreatePen(PS_SOLID, 1, COL_HANDLE);
        HGDIOBJ ob = SelectObject(dc, br);
        HGDIOBJ op = SelectObject(dc, pen);
        Polygon(dc, pts, 3);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(br);
        DeleteObject(pen);
    }

    // ---------- play cursor ----------
    double play = GetPlayPosition();
    if (play >= A.t0 && play <= A.t0 + A.span) {
        int x = TimeToX(play);
        LineC(dc, x, RULER_BOT, x, trackBot, COL_PLAYCUR, 2);
        // read-only marker in the handle strip
        FillRectC(dc, x - 4, HBAR_H - 10, x + 5, HBAR_H - 3, COL_PLAYCUR);
    }

    // ---------- info bar ----------
    FillRectC(dc, 0, H - INFO_H, W, H, COL_RULER);
    LineC(dc, 0, H - INFO_H, W, H - INFO_H, COL_RULER_SEP);
    FillRectC(dc, 0, H - INFO_H, 7, H,
              A.mode == MODE_NOTE ? COL_BAR_HL : COL_PLAYCUR);

    std::string info;
    {
        char b[512];
        int bpmBar = A.sel_measure > 0 ? A.sel_measure : MeasureAtTime(A.t0);
        int idx = 0;
        for (int i = 0; i < (int)tm.size(); ++i) {
            if (tm[i].measure <= bpmBar) idx = i;
            else break;
        }
        sprintf_s(b,
                  "[%s]  %.160s   |   小节 %d   |   BPM %.3f   |   %d/%d   |   视口 %.2fs"
                  "   |   [M]模式 [T]换轨 [F]同步 [滚轮]缩放",
                  A.mode == MODE_NOTE ? "对音符" : "对音频",
                  trName[0] ? trName : "(无)",
                  A.sel_measure > 0 ? A.sel_measure : MeasureAtTime(A.t0),
                  tm[idx].bpm, tm[idx].num, tm[idx].den, A.span);
        info = b;
    }
    TextCStr(dc, 15, H - INFO_H + 8, info, COL_TEXT_DIM, A.font_small);
}

// ============================================================================
//  Drag logic
// ============================================================================

static void   SnapshotNotes();
static void   RestoreNotes();
static double SnapTime(int x);
static void   ResetSnap();

// Make sure a real tempo marker sits exactly on the start of `measure`.
//
// Dragging a bar line only re-times the segment BEFORE that bar, so without a
// marker on the bar itself nothing is written to the tempo map and the next bar
// keeps the old tempo. Lua build did the same: insert a marker equal to the
// previous tempo at the drag point, then change the previous tempo.
static void EnsureMarkerAtMeasure(int measure, const std::vector<TempoPt>& tm)
{
    double t = MeasureStartTime(tm, measure);

    int n = CountTempoTimeSigMarkers(nullptr);
    for (int i = 0; i < n; ++i) {
        double mt = 0.0, bp = 0.0, bpm = 0.0;
        int mp = 0, num = 0, den = 0;
        bool lin = false;
        if (!GetTempoTimeSigMarker(nullptr, i, &mt, &mp, &bp, &bpm, &num, &den, &lin))
            continue;
        if (std::fabs(mt - t) < 1e-3) return;   // already there
    }

    int idx = 0;
    for (int i = 0; i < (int)tm.size(); ++i) {
        if (tm[i].measure < measure) idx = i;
        else if (tm[i].measure > measure) break;
    }

    SetTempoTimeSigMarker(nullptr, -1, t, -1, -1.0, tm[idx].bpm,
                          tm[idx].num, tm[idx].den, false);
    LogMsg("EnsureMarkerAtMeasure: inserted a tempo marker");
}

static void BeginBarDrag(int measure)
{
    std::vector<TempoPt> tm = GetTempoMap();

    A.dragging_bar  = true;
    A.drag_measure  = measure;
    A.drag_qn       = QNOfMeasure(tm, measure);
    A.drag_orig_t   = TimeMap2_QNToTime(nullptr, A.drag_qn);
    A.drag_target   = A.drag_orig_t;
    A.drag_anchor_t = A.drag_orig_t;
    A.sel_measure   = measure;
    ResetSnap();

    // The segment that gets re-timed is the marker STRICTLY BEFORE this bar.
    // Using "measure <= measure" here would pick up the anchor marker we are
    // about to insert on the bar itself, making the segment length zero and
    // driving the solved BPM into the floor value.
    int idx = -1;
    for (int i = 0; i < (int)tm.size(); ++i) {
        if (tm[i].measure < measure) idx = i;
        else if (tm[i].measure > measure) break;
    }
    if (idx >= 0) {
        A.drag_seg_idx  = idx;
        A.drag_seg_time = tm[idx].time;
        A.drag_seg_qn   = tm[idx].qn;
        A.drag_num      = tm[idx].num;
        A.drag_den      = tm[idx].den;
        A.drag_bpm_seg  = tm[idx].bpm;
    } else {
        A.drag_seg_idx  = -1;
        A.drag_seg_time = 0.0;
        A.drag_seg_qn   = 0.0;
        A.drag_num      = 4;
        A.drag_den      = 4;
        A.drag_bpm_seg  = Master_GetTempo();
    }

    // remember every marker that used to follow the dragged bar, by QN
    A.after.clear();
    for (int i = 0; i < (int)tm.size(); ++i) {
        if (tm[i].time > A.drag_orig_t + 1e-6) {
            AfterMarker am;
            am.qn  = tm[i].qn;
            am.bpm = tm[i].bpm;
            am.num = tm[i].num;
            am.den = tm[i].den;
            A.after.push_back(am);
        }
    }

    A.dirty_undo = true;
    Undo_BeginBlock();

    EnsureMarkerAtMeasure(measure, tm);

    {
        char b[224];
        sprintf_s(b,
                  "BeginBarDrag: measure=%d mode=%d seg=%d segT=%.4f qnDist=%.3f"
                  " bpmSeg=%.3f after=%d",
                  measure, A.mode, A.drag_seg_idx, A.drag_seg_time,
                  A.drag_qn - A.drag_seg_qn, A.drag_bpm_seg, (int)A.after.size());
        LogMsg(b);
    }

    if (A.mode == MODE_NOTE) SnapshotNotes();
}

static void ApplyBarDrag(double target)
{
    double tSeg     = A.drag_seg_time;
    double qSeg     = A.drag_seg_qn;
    double qnTarget = A.drag_qn;

    if (target < tSeg + 0.02) target = tSeg + 0.02;

    double qnDist = qnTarget - qSeg;
    if (qnDist < 1e-6) return;               // nothing sensible to solve

    // The QN distance from the segment start to the dragged bar is fixed.
    // Solve bpm so that qnDist / bpm * 60 == target - tSeg.
    double newBpm = qnDist * 60.0 / (target - tSeg);
    if (newBpm < 1.0)   newBpm = 1.0;
    if (newBpm > 1000.0) newBpm = 1000.0;

    if (A.drag_seg_idx >= 0) {
        SetTempoTimeSigMarker(nullptr, A.drag_seg_idx, tSeg, -1, -1.0,
                              newBpm, A.drag_num, A.drag_den, false);
    } else {
        SetTempoTimeSigMarker(nullptr, -1, 0.0, -1, -1.0,
                              newBpm, A.drag_num, A.drag_den, false);
    }

    // Drop everything after the re-timed segment: the anchor plus every marker
    // that used to follow. They are rebuilt below from their musical position.
    for (int i = CountTempoTimeSigMarkers(nullptr) - 1; i >= 0; --i) {
        double mt = 0.0, bp = 0.0, bpm = 0.0;
        int mp = 0, num = 0, den = 0;
        bool lin = false;
        if (!GetTempoTimeSigMarker(nullptr, i, &mt, &mp, &bp, &bpm, &num, &den, &lin))
            continue;
        if (mt > tSeg + 1e-6) DeleteTempoTimeSigMarker(nullptr, i);
    }

    // anchor: the bar keeps the tempo it had before the drag
    double anchorT = TimeMap2_QNToTime(nullptr, qnTarget);
    SetTempoTimeSigMarker(nullptr, -1, anchorT, -1, -1.0,
                          A.drag_bpm_seg, A.drag_num, A.drag_den, false);

    // everything that used to follow, at its original musical position
    for (size_t i = 0; i < A.after.size(); ++i) {
        double t = TimeMap2_QNToTime(nullptr, A.after[i].qn);
        SetTempoTimeSigMarker(nullptr, -1, t, -1, -1.0,
                              A.after[i].bpm, A.after[i].num, A.after[i].den, false);
    }

    A.drag_anchor_t = anchorT;
    A.drag_target   = target;
    UpdateArrange();
}

static void EndBarDrag()
{
    A.dragging_bar = false;
    ResetSnap();

    {
        char b[128];
        sprintf_s(b, "EndBarDrag: mode=%d", A.mode);
        LogMsg(b);
    }

    // mode A: put every note back where it was in wall-clock time
    if (A.mode == MODE_NOTE) {
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        RestoreNotes();
        QueryPerformanceCounter(&b);
        char t[160];
        sprintf_s(t, "RestoreNotes took %.1f ms",
                  (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart);
        LogMsg(t);
    }

    // The timer only repaints while dragging or playing, so without this the
    // panel would keep showing the mid-drag frame until the next mouse move.
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, TRUE);

    // How far did the bar line actually land from the snap target? At a
    // 0.05 s viewport one millisecond is ~25 px, so this number is the thing
    // that shows up as "the note no longer lines up".
    {
        std::vector<TempoPt> tm = GetTempoMap();
        double actual = MeasureStartTime(tm, A.drag_measure);
        char b[256];
        sprintf_s(b, "EndBarDrag: measure=%d target=%.6f actual=%.6f delta=%+.3f ms",
                  A.drag_measure, A.drag_target, actual,
                  (actual - A.drag_target) * 1000.0);
        LogMsg(b);
    }

    if (A.dirty_undo) {
        A.dirty_undo = false;
        Undo_EndBlock(A.mode == MODE_NOTE
                      ? "GP: 拖动小节线对齐音符"
                      : "GP: 拖动小节线对齐音频", -1);
    }
    UpdateArrange();
}

// ---- note pinning (mode A) -------------------------------------------------
// In note mode the tempo change moves every MIDI note in wall-clock time. We
// record where each note sat in seconds before the drag and rewrite its PPQ on
// mouse-up, so after the drag the notes are exactly where they started and the
// bar lines have moved onto them.

static void SnapshotNotes()
{
    g_noteSnap.clear();

    // EVERY track, not just the selected one: in note mode the whole project's
    // notes must keep their wall-clock position, otherwise dragging a bar line
    // silently re-times every track that is not currently selected.
    int ntracks = CountTracks(nullptr);
    for (int ti = 0; ti < ntracks; ++ti) {
        MediaTrack* tr = GetTrack(nullptr, ti);
        if (!tr) continue;
        int nitems = CountTrackMediaItems(tr);
        for (int i = 0; i < nitems; ++i) {
            MediaItem* it = GetTrackMediaItem(tr, i);
            MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
            if (!tk) continue;
            int notes = 0, cc = 0, sysex = 0;
            if (!MIDI_CountEvts(tk, &notes, &cc, &sysex)) continue;
            for (int k = 0; k < notes; ++k) {
                bool s = false, mu = false;
                double sp = 0.0, ep = 0.0;
                int ch = 0, pitch = 0, vel = 0;
                if (!MIDI_GetNote(tk, k, &s, &mu, &sp, &ep, &ch, &pitch, &vel)) continue;
                NoteSnap ns;
                ns.take     = tk;
                ns.track    = tr;
                ns.idx      = k;
                ns.pitch    = pitch;
                ns.sel      = s;
                ns.startSec = MIDI_GetProjTimeFromPPQPos(tk, sp);
                ns.endSec   = MIDI_GetProjTimeFromPPQPos(tk, ep);
                ns.startPpq = sp;
                ns.endPpq   = ep;
                g_noteSnap.push_back(ns);
            }
        }
    }

    LogMsg(("SnapshotNotes: captured " + std::to_string(g_noteSnap.size()) +
            " notes on " + std::to_string(ntracks) + " tracks").c_str());
}

// Rewrite every pinned note of one take with a SINGLE MIDI_SetAllEvts call.
//
// MIDI_SetNote() linear-scans the take's event list for the note index, so
// pinning n notes is O(n^2) -- 2790 notes measured 851 ms. Reading the whole
// event buffer, patching the ticks and writing it back once is O(n).
//
// Event layout from the SDK: { int offset, char flag, int msglen, msg[] },
// where offset is MIDI ticks since the previous event and REAPER's tick
// resolution is 960 per quarter note.
static bool RestoreTakeFast(MediaItem_Take* take)
{
    // NeedBig: REAPER only reports the required size when it is handed a real
    // buffer that turns out to be too small. Passing nullptr just returns
    // without touching sz (which is why this always looked like an empty take).
    int sz = 1 << 20;                       // 1 MB starting guess
    std::vector<char> buf((size_t)sz);
    if (!MIDI_GetAllEvts(take, buf.data(), &sz)) {
        if (sz <= 0) {
            LogMsg("  MIDI_GetAllEvts: size query returned 0");
            return false;
        }
        buf.assign((size_t)sz, 0);
        if (!MIDI_GetAllEvts(take, buf.data(), &sz)) {
            LogMsg("  MIDI_GetAllEvts: second call failed");
            return false;
        }
    }
    if (sz <= 0) {
        LogMsg("  MIDI_GetAllEvts: empty buffer");
        return false;
    }

    // Dump the first bytes once so the real buffer layout can be read off the
    // log instead of guessed from the SDK comment.
    {
        int n = sz < 64 ? sz : 64;
        std::string hex;
        char t[8];
        for (int i = 0; i < n; ++i) {
            sprintf_s(t, "%02X ", (unsigned char)buf[(size_t)i]);
            hex += t;
        }
        LogMsg(("  evts: sz=" + std::to_string(sz) + " head=" + hex).c_str());
    }

    struct Ev { int off; char flag; std::vector<char> msg; };
    std::vector<Ev> evs;
    evs.reserve(4096);

    size_t p = 0;
    while (p + 9 <= (size_t)sz) {
        Ev e;
        int mlen = 0;
        memcpy(&e.off, buf.data() + p, 4);
        e.flag = buf[p + 4];
        memcpy(&mlen, buf.data() + p + 5, 4);
        p += 9;
        if (mlen < 0 || p + (size_t)mlen > (size_t)sz) return false;
        e.msg.assign(buf.begin() + (ptrdiff_t)p,
                     buf.begin() + (ptrdiff_t)(p + (size_t)mlen));
        p += (size_t)mlen;
        evs.push_back(std::move(e));
    }
    if (evs.empty()) return false;

    // ---- detect the event-buffer tick resolution -------------------------
    // The SDK documents the offsets only as "MIDI ticks". 960 per quarter note
    // was assumed but the matching never fired, so derive it from the data:
    // the first note-on in the buffer is the earliest note, and so is the
    // smallest PPQ in the snapshot for this take.
    double TPQ = 0.0;
    {
        long long at = 0, firstOn = -1;
        for (size_t i = 0; i < evs.size(); ++i) {
            if (evs[i].off < 0) { at = -1; break; }
            at += (long long)evs[i].off;
            const std::vector<char>& m = evs[i].msg;
            if (m.size() >= 3) {
                unsigned char st = (unsigned char)m[0];
                if ((st & 0xF0) == 0x90 && (unsigned char)m[2] > 0) {
                    firstOn = at;
                    break;
                }
            }
        }

        double  firstPpq = 0.0;
        bool    havePpq  = false;
        for (size_t i = 0; i < g_noteSnap.size(); ++i) {
            const NoteSnap& ns = g_noteSnap[i];
            if (ns.take != take) continue;
            if (!havePpq || ns.startPpq < firstPpq) {
                firstPpq = ns.startPpq;
                havePpq  = true;
            }
        }

        if (firstOn > 0 && havePpq && firstPpq > 1e-9) {
            double r = (double)firstOn / firstPpq;
            // r == 1.0 is a legitimate answer: MIDI_GetNote's PPQ and the
            // event-buffer ticks turn out to be the same unit. Requiring r > 1
            // rejected exactly that case.
            if (r > 0.1 && r < 100000.0) TPQ = r;
        }

        char b[192];
        sprintf_s(b, "  tpq probe: firstOn=%lld firstPpq=%.6f -> tpq=%.4f",
                  firstOn, firstPpq, TPQ);
        LogMsg(b);
    }

    if (TPQ < 1.0) {
        LogMsg("  tpq probe failed; falling back");
        return false;
    }

    std::vector<std::pair<long long, long long> > ends;
    std::vector<std::pair<long long, long long> > starts;
    {
        std::vector<std::pair<long long, long long> > tmp;
        for (size_t i = 0; i < g_noteSnap.size(); ++i) {
            const NoteSnap& ns = g_noteSnap[i];
            if (ns.take != take) continue;
            double sp = MIDI_GetPPQPosFromProjTime(take, ns.startSec);
            double ep = MIDI_GetPPQPosFromProjTime(take, ns.endSec);
            starts.push_back(std::make_pair((long long)llround(ns.startPpq * TPQ),
                                            (long long)llround(sp * TPQ)));
            ends.push_back(std::make_pair((long long)llround(ns.endPpq * TPQ),
                                          (long long)llround(ep * TPQ)));
        }
        std::sort(starts.begin(), starts.end());
        std::sort(ends.begin(), ends.end());
    }
    if (starts.empty()) return false;

    auto lookup = [](const std::vector<std::pair<long long, long long> >& v,
                     long long key, long long* out) -> bool {
        // nearest entry within 2 ticks
        auto it = std::lower_bound(v.begin(), v.end(),
                                   std::make_pair(key, (long long)LLONG_MIN));
        bool ok = false;
        long long bestDelta = 3;
        if (it != v.end() && llabs(it->first - key) < bestDelta) {
            bestDelta = llabs(it->first - key);
            *out = it->second;
            ok = true;
        }
        if (it != v.begin()) {
            --it;
            if (llabs(it->first - key) < bestDelta) {
                bestDelta = llabs(it->first - key);
                *out = it->second;
                ok = true;
            }
        }
        return ok;
    };

    long long absTick = 0;
    long long prevNew = 0;
    bool patched = false;

    for (size_t i = 0; i < evs.size(); ++i) {
        Ev& e = evs[i];
        absTick += (long long)e.off;

        long long newTick = absTick;
        if (e.msg.size() >= 3) {
            unsigned char st  = (unsigned char)e.msg[0];
            int           type = st & 0xF0;
            unsigned char vel  = (unsigned char)e.msg[2];
            long long     mapped = 0;
            if (type == 0x90 && vel > 0) {
                if (lookup(starts, absTick, &mapped)) { newTick = mapped; patched = true; }
            } else if (type == 0x80 || (type == 0x90 && vel == 0)) {
                if (lookup(ends, absTick, &mapped)) { newTick = mapped; patched = true; }
            }
        }

        if (newTick < prevNew) newTick = prevNew;   // events must stay ordered
        e.off = (int)(newTick - prevNew);
        prevNew = newTick;
    }
    if (!patched) {
        LogMsg("  no note tick matched; falling back");
        return false;
    }

    std::vector<char> out;
    out.reserve(buf.size() + 64);
    for (size_t i = 0; i < evs.size(); ++i) {
        Ev& e = evs[i];
        int mlen = (int)e.msg.size();
        out.insert(out.end(), (const char*)&e.off, (const char*)&e.off + 4);
        out.push_back(e.flag);
        out.insert(out.end(), (const char*)&mlen, (const char*)&mlen + 4);
        out.insert(out.end(), e.msg.begin(), e.msg.end());
    }

    if (!MIDI_SetAllEvts(take, out.data(), (int)out.size())) return false;
    MIDI_Sort(take);
    return true;
}

static void RestoreNotes()
{
    if (g_noteSnap.empty()) {
        LogMsg("RestoreNotes: nothing captured, skip");
        return;
    }

    std::vector<MediaItem_Take*> takes;
    for (size_t i = 0; i < g_noteSnap.size(); ++i) {
        MediaItem_Take* tk = g_noteSnap[i].take;
        if (tk && std::find(takes.begin(), takes.end(), tk) == takes.end())
            takes.push_back(tk);
    }

    // Precision over speed: MIDI_SetAllEvts works in whole ticks, and rounding
    // double PPQ to an integer tick loses up to half a tick. At a 0.05 s
    // viewport that is around 8 px, which is exactly the misalignment that the
    // Lua build never had (it has always used MIDI_SetNote with a double PPQ).
    int written = 0, failed = 0;
    int probed = 0;
    for (size_t i = 0; i < g_noteSnap.size(); ++i) {
        NoteSnap& ns = g_noteSnap[i];
        if (!ns.take) { ++failed; continue; }
        double sp = MIDI_GetPPQPosFromProjTime(ns.take, ns.startSec);
        double ep = MIDI_GetPPQPosFromProjTime(ns.take, ns.endSec);
        if (ep <= sp) ep = sp + 0.001;
        bool nosort = true;
        bool ok = MIDI_SetNote(ns.take, ns.idx, nullptr, nullptr, &sp, &ep,
                               nullptr, nullptr, nullptr, &nosort);
        if (ok) {
            ++written;
            if (probed < 3) {
                // did the note actually land where the snapshot said it was?
                double back = MIDI_GetProjTimeFromPPQPos(ns.take, sp);
                char b[256];
                sprintf_s(b, "  note[%d] want=%.6f got=%.6f delta=%+.3f ms ppq=%.6f",
                          probed, ns.startSec, back,
                          (back - ns.startSec) * 1000.0, sp);
                LogMsg(b);
                ++probed;
            }
        } else {
            ++failed;
        }
    }
    for (size_t i = 0; i < takes.size(); ++i) MIDI_Sort(takes[i]);

    {
        char b[192];
        sprintf_s(b, "RestoreNotes: takes=%d written=%d failed=%d",
                  (int)takes.size(), written, failed);
        LogMsg(b);
    }
    g_noteSnap.clear();
}

// ---- snapping --------------------------------------------------------------
// Priority: note head/tail (mode A only) > project marker > project grid.
// Same order and the same 9 px tolerance as the Lua build.

static void ResetSnap()
{
    g_snapKind = 0;
    g_snapX = -10000;
    g_snapWhat = "";
}

static double SnapTime(int x)
{
    // sticky: hold the previous lock while the pointer stays nearby
    if (g_snapKind != 0 && std::abs(x - g_snapX) <= 8) return g_snapT;

    double t = XToTime(x);
    int vw = std::max(1, ViewW);
    double secPerPx = A.span / (double)vw;
    double tolT = 12.0 * secPerPx;
    g_snapKind = 0;

    // 1) note heads / tails
    if (A.mode == MODE_NOTE) {
        double best = t, bd = tolT;
        bool found = false;

        if (A.dragging_bar && !g_noteSnap.empty()) {
            // During a drag the live tempo already moved every note, so the
            // snapshot holds the only positions that matter: they are exactly
            // what RestoreNotes will write back on mouse-up. Snapping to the
            // live positions made the bar land somewhere the notes no longer
            // were (always slightly late, hence the note looked shifted left).
            MediaTrack* tr = DisplayTrack();
            for (size_t i = 0; i < g_noteSnap.size(); ++i) {
                const NoteSnap& ns = g_noteSnap[i];
                if (ns.track != tr) continue;
                double cand[2] = { ns.startSec, ns.endSec };
                for (int q = 0; q < 2; ++q) {
                    if (cand[q] < A.t0 || cand[q] > A.t0 + A.span) continue;
                    double d = std::fabs(cand[q] - t);
                    if (d < bd) { bd = d; best = cand[q]; found = true; }
                }
            }
        } else {
            MediaTrack* tr = DisplayTrack();
            if (tr) {
                int nitems = CountTrackMediaItems(tr);
                for (int i = 0; i < nitems; ++i) {
                    MediaItem* it = GetTrackMediaItem(tr, i);
                    MediaItem_Take* tk = it ? GetActiveTake(it) : nullptr;
                    if (!tk) continue;
                    int notes = 0, cc = 0, sysex = 0;
                    if (!MIDI_CountEvts(tk, &notes, &cc, &sysex)) continue;
                    for (int k = 0; k < notes; ++k) {
                        bool s = false, mu = false;
                        double sp = 0.0, ep = 0.0;
                        int ch = 0, pitch = 0, vel = 0;
                        if (!MIDI_GetNote(tk, k, &s, &mu, &sp, &ep, &ch, &pitch, &vel)) continue;
                        double cand[2] = {
                            MIDI_GetProjTimeFromPPQPos(tk, sp),
                            MIDI_GetProjTimeFromPPQPos(tk, ep)
                        };
                        for (int q = 0; q < 2; ++q) {
                            if (cand[q] < A.t0 || cand[q] > A.t0 + A.span) continue;
                            double d = std::fabs(cand[q] - t);
                            if (d < bd) { bd = d; best = cand[q]; found = true; }
                        }
                    }
                }
            }
        }

        if (found) {
            if (g_snapKind != 1) {
                char b[192];
                sprintf_s(b, "  snap: NOTE t=%.6f -> %.6f d=%.6f tolT=%.6f",
                          t, best, best - t, tolT);
                LogMsg(b);
            }
            g_snapKind = 1; g_snapT = best; g_snapX = x; g_snapWhat = "音符";
            return best;
        }
    }

    // 2) project markers / regions
    {
        int nmarks = 0, nregions = 0;
        CountProjectMarkers(nullptr, &nmarks, &nregions);
        int total = nmarks + nregions;
        double best = t, bd = tolT;
        bool found = false;
        for (int i = 0; i < total; ++i) {
            bool isrgn = false;
            double pos = 0.0, rgnend = 0.0;
            const char* name = nullptr;
            int idxnum = 0;
            if (EnumProjectMarkers2(nullptr, i, &isrgn, &pos, &rgnend, &name, &idxnum) <= 0)
                continue;
            if (pos < A.t0 || pos > A.t0 + A.span) continue;   // on-screen only
            double d = std::fabs(pos - t);
            if (d < bd) { bd = d; best = pos; found = true; }
        }
        if (found) {
            g_snapKind = 2; g_snapT = best; g_snapX = x; g_snapWhat = "标记";
            return best;
        }
    }

    // 3) project grid — same formulation as the Lua build, which is known to
    // line up with the arrange grid: division is used directly as the QN step.
    {
        double division = 0.0;
        int swingmode = 0;
        double swingamt = 0.0;
        GetSetProjectGrid(nullptr, false, &division, &swingmode, &swingamt);
        if (division > 1e-6) {
            double qn = TimeMap2_timeToQN(nullptr, t);
            double sq = std::floor(qn / division + 0.5) * division;
            double st = TimeMap2_QNToTime(nullptr, sq);
            if (std::fabs(st - t) < tolT) {
                g_snapKind = 3; g_snapT = st; g_snapX = x; g_snapWhat = "网格";
                return st;
            }
        }
    }

    return t;
}

// ============================================================================
//  Hit testing
// ============================================================================

static int HitTestBarLine(int x, int tolerance)
{
    std::vector<TempoPt> tm = GetTempoMap();
    int mFirst = MeasureAtTime(A.t0) - 1;
    if (mFirst < 1) mFirst = 1;
    int mLast = MeasureAtTime(A.t0 + A.span) + 1;

    int best = -1, bestDist = tolerance + 1;
    for (int m = mFirst; m <= mLast; ++m) {
        double t = MeasureStartTime(tm, m);
        int bx = TimeToX(t);
        int d = std::abs(bx - x);
        if (d <= tolerance && d < bestDist) { bestDist = d; best = m; }
    }
    return best;
}

static bool HitTestCursorHandle(int x, int y)
{
    if (y >= HBAR_H) return false;   // handle strip only, never the ruler
    double cur = GetCursorPosition();
    int cx = TimeToX(cur);
    return std::abs(cx - x) <= 9;
}

// ============================================================================
//  Window procedure
// ============================================================================

static void EnsureFonts()
{
    if (!A.font) {
        A.font = CreateFontW(-21, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                             L"Microsoft YaHei UI");
    }
    if (!A.font_big) {
        A.font_big = CreateFontW(-27, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                 L"Microsoft YaHei UI");
    }
    if (!A.font_small) {
        A.font_small = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
                                   L"Microsoft YaHei UI");
    }
}

static LRESULT CALLBACK PanelProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        EnsureFonts();
        return 0;

    case WM_SIZE:
        // force a full repaint of the new client area
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)lp;
        mm->ptMinTrackSize.x = 480;
        mm->ptMinTrackSize.y = 220;
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);

        RECT rc;
        GetClientRect(hwnd, &rc);
        int W = rc.right - rc.left;
        int H = rc.bottom - rc.top;
        if (W < 4 || H < 4) { EndPaint(hwnd, &ps); return 0; }

        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, W, H);
        HGDIOBJ oldb = SelectObject(mem, bmp);

        PaintPanel(mem, W, H);

        BitBlt(dc, 0, 0, W, H, mem, 0, 0, SRCCOPY);

        SelectObject(mem, oldb);
        DeleteObject(bmp);
        DeleteDC(mem);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp);
        int y = GET_Y_LPARAM(lp);
        SetCapture(hwnd);
        SetFocus(hwnd);

        if (HitTestCursorHandle(x, y)) {
            A.dragging_cursor = true;
            return 0;
        }

        // bar lines only exist below the handle strip
        if (y >= RULER_TOP) {
            int m = HitTestBarLine(x, 8);
            if (m >= 0) {
                BeginBarDrag(m);
                return 0;
            }
        }

        // plain click anywhere else: seek the edit cursor, exactly like
        // clicking REAPER's own ruler
        SetEditCurPos(XToTime(x), true, false);
        A.sel_measure = MeasureAtTime(XToTime(x));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lp);
        A.hover_t = XToTime(x);

        if (A.panning) {
            int vw = std::max(1, ViewW);
            A.t0 = A.pan_start_t0 - (double)(x - A.pan_start_x) / (double)vw * A.span;
            if (A.t0 < 0.0) A.t0 = 0.0;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (A.dragging_cursor) {
            SetEditCurPos(XToTime(x), true, false);
            return 0;
        }
        if (A.dragging_bar) {
            double target = SnapTime(x);
            A.drag_target = target;
            ApplyBarDrag(target);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        int hy = GET_Y_LPARAM(lp);
        int m = (hy >= RULER_TOP) ? HitTestBarLine(x, 8) : -1;
        HCURSOR want = (m >= 0 || HitTestCursorHandle(x, hy))
                       ? LoadCursor(nullptr, IDC_SIZEWE)
                       : LoadCursor(nullptr, IDC_ARROW);
        SetCursor(want);
        return 0;
    }

    case WM_LBUTTONUP:
        if (A.dragging_bar)      EndBarDrag();
        if (A.dragging_cursor)   A.dragging_cursor = false;
        ReleaseCapture();
        return 0;

    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        ScreenToClient(hwnd, &pt);
        double at = XToTime(pt.x);
        double factor = (delta > 0) ? 0.85 : 1.0 / 0.85;
        double newSpan = A.span * factor;
        if (newSpan < 0.05) newSpan = 0.05;
        if (newSpan > 600.0) newSpan = 600.0;
        A.t0 = at - (at - A.t0) * (newSpan / A.span);
        A.span = newSpan;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MBUTTONDOWN: {
        A.panning = true;
        A.pan_start_x = GET_X_LPARAM(lp);
        A.pan_start_t0 = A.t0;
        SetCapture(hwnd);
        return 0;
    }

    case WM_MBUTTONUP:
        A.panning = false;
        ReleaseCapture();
        return 0;

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) { ShowWindow(hwnd, SW_HIDE); g_visible = false; return 0; }
        if (wp == VK_SPACE) {
            // same transport as the main window: Play/stop
            Main_OnCommand(40044, 0);
            return 0;
        }
        if (wp == 'M') {
            A.mode = (A.mode == MODE_NOTE) ? MODE_AUDIO : MODE_NOTE;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        if (wp == 'F') {
            double a = 0, b = 0;
            GetSet_ArrangeView2(nullptr, false, 0, 0, &a, &b);
            if (b > a) { A.t0 = a; A.span = b - a; InvalidateRect(hwnd, nullptr, FALSE); }
            return 0;
        }
        if (wp == 'T') {
            int n = CountTracks(nullptr);
            if (n > 0) {
                int cur = 0;
                for (int i = 0; i < n; ++i) {
                    MediaTrack* tr = GetTrack(nullptr, i);
                    if (tr && GetMediaTrackInfo_Value(tr, "I_SELECTED") > 0.5) { cur = i; break; }
                }
                int next = (cur + 1) % n;
                for (int i = 0; i < n; ++i)
                    SetMediaTrackInfo_Value(GetTrack(nullptr, i), "I_SELECTED", i == next ? 1 : 0);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        return 0;

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        g_visible = false;
        return 0;

    case WM_DESTROY:
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================================
//  Arrange-timeline overlay
//
//  A child window of REAPER's own time ruler (class REAPERTimeDisplay). Its
//  window region is the UNION of a narrow strip around every bar line, so the
//  strips are the only pixels it owns -- every other pixel still belongs to
//  REAPER and its mouse handling is untouched. Dragging a strip drags that bar.
// ============================================================================

static HWND g_overlay       = nullptr;
static HWND g_overlayParent = nullptr;
static bool g_overlayDrag   = false;

static const wchar_t* kOverlayClass = L"GPMeasureDragOverlay";

static void GetArrangeRange(double* t0, double* t1)
{
    *t0 = 0.0; *t1 = 1.0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, t0, t1);
    if (*t1 <= *t0 + 1e-9) *t1 = *t0 + 1.0;
}

struct FindCtx { const wchar_t* cls; HWND found; };

static BOOL CALLBACK FindByClassProc(HWND h, LPARAM lp)
{
    FindCtx* ctx = (FindCtx*)lp;
    wchar_t buf[256] = {0};
    GetClassNameW(h, buf, 255);
    if (wcscmp(buf, ctx->cls) == 0) { ctx->found = h; return FALSE; }
    return TRUE;
}

static HWND FindDescendantByClass(HWND root, const wchar_t* cls)
{
    FindCtx ctx = { cls, nullptr };
    EnumChildWindows(root, FindByClassProc, (LPARAM)&ctx);
    return ctx.found;
}

static int OverlayTimeToX(double t, double t0, double t1, int w)
{
    if (t1 <= t0 || w <= 0) return 0;
    return (int)std::lround((t - t0) / (t1 - t0) * (double)w);
}

static int OverlayHitTest(int x, int w)
{
    double t0 = 0.0, t1 = 1.0;
    GetArrangeRange(&t0, &t1);
    std::vector<TempoPt> tm = GetTempoMap();

    int mFirst = MeasureAtTime(t0) - 1;
    if (mFirst < 1) mFirst = 1;
    int mLast  = MeasureAtTime(t1) + 1;

    int best = -1, bestDist = 9999;
    for (int m = mFirst; m <= mLast; ++m) {
        double t = MeasureStartTime(tm, m);
        int bx = OverlayTimeToX(t, t0, t1, w);
        int d = std::abs(bx - x);
        if (d < bestDist) { bestDist = d; best = m; }
    }
    return (bestDist <= 7) ? best : -1;
}

// SnapTime() works in the panel's coordinate system; borrow it for the overlay
// by temporarily adopting the arrange view.
static double OverlaySnapTime(int x, int w)
{
    double t0 = 0.0, t1 = 1.0;
    GetArrangeRange(&t0, &t1);

    double savedT0 = A.t0, savedSpan = A.span;
    int    savedW  = ViewW;

    A.t0   = t0;
    A.span = t1 - t0;
    ViewW  = std::max(1, w);

    double r = SnapTime(x);

    A.t0   = savedT0;
    A.span = savedSpan;
    ViewW  = savedW;
    return r;
}

static void UpdateOverlayRegion()
{
    if (!g_overlay || !IsWindow(g_overlay)) return;
    if (!g_overlayParent || !IsWindow(g_overlayParent)) return;

    RECT rc;
    GetClientRect(g_overlayParent, &rc);
    int w = rc.right, h = rc.bottom;
    if (w <= 0 || h <= 0) return;

    SetWindowPos(g_overlay, nullptr, 0, 0, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);

    double t0 = 0.0, t1 = 1.0;
    GetArrangeRange(&t0, &t1);
    std::vector<TempoPt> tm = GetTempoMap();

    int mFirst = MeasureAtTime(t0) - 1;
    if (mFirst < 1) mFirst = 1;
    int mLast  = MeasureAtTime(t1) + 1;
    if (mLast - mFirst > 2000) mLast = mFirst + 2000;

    HRGN total = CreateRectRgn(0, 0, 0, 0);
    int n = 0;
    for (int m = mFirst; m <= mLast; ++m) {
        double t = MeasureStartTime(tm, m);
        int x = OverlayTimeToX(t, t0, t1, w);
        if (x < -8 || x > w + 8) continue;
        HRGN r = CreateRectRgn(x - 6, 0, x + 6, h);
        CombineRgn(total, total, r, RGN_OR);
        DeleteObject(r);
        ++n;
    }

    if (n == 0) { DeleteObject(total); return; }
    SetWindowRgn(g_overlay, total, TRUE);   // system owns `total` on success
}

static void DestroyOverlay();

static LRESULT CALLBACK OverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEACTIVATE:
        // Never take focus away from REAPER: otherwise the global keyboard
        // shortcuts stop working as soon as a handle is clicked.
        return MA_NOACTIVATE;

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);

        RECT rc;
        GetClientRect(hwnd, &rc);
        int w = rc.right, h = rc.bottom;

        double t0 = 0.0, t1 = 1.0;
        GetArrangeRange(&t0, &t1);
        std::vector<TempoPt> tm = GetTempoMap();

        int mFirst = MeasureAtTime(t0) - 1;
        if (mFirst < 1) mFirst = 1;
        int mLast  = MeasureAtTime(t1) + 1;

        for (int m = mFirst; m <= mLast; ++m) {
            double t = MeasureStartTime(tm, m);
            int x = OverlayTimeToX(t, t0, t1, w);
            if (x < -8 || x > w + 8) continue;

            bool hot = g_overlayDrag && m == A.drag_measure;
            RECT hr = { x - 4, 1, x + 5, h - 1 };
            HBRUSH br = CreateSolidBrush(hot ? RGB(255, 235, 120)
                                             : RGB(255, 170, 56));
            FillRect(dc, &hr, br);
            DeleteObject(br);

            // grip dots
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(60, 40, 10));
            HGDIOBJ op = SelectObject(dc, pen);
            for (int y = 6; y < h - 6; y += 7) {
                MoveToEx(dc, x - 2, y, nullptr);
                LineTo(dc, x + 3, y);
            }
            SelectObject(dc, op);
            DeleteObject(pen);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);
        int m = OverlayHitTest(x, rc.right);
        if (m >= 0) {
            BeginBarDrag(m);
            g_overlayDrag = true;
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!g_overlayDrag) return 0;
        int x = GET_X_LPARAM(lp);
        RECT rc;
        GetClientRect(hwnd, &rc);
        double target = OverlaySnapTime(x, rc.right);
        ApplyBarDrag(target);
        UpdateOverlayRegion();
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_LBUTTONUP: {
        if (g_overlayDrag) {
            g_overlayDrag = false;
            EndBarDrag();
            ReleaseCapture();
            UpdateOverlayRegion();
            InvalidateRect(hwnd, nullptr, TRUE);
        }
        return 0;
    }

    case WM_RBUTTONDOWN:
        DestroyOverlay();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void CreateOverlay()
{
    if (g_overlay && IsWindow(g_overlay)) return;

    HWND main = GetMainHwnd();
    if (!main) { LogMsg("overlay: no main hwnd"); return; }

    g_overlayParent = FindDescendantByClass(main, L"REAPERTimeDisplay");
    if (!g_overlayParent) {
        LogMsg("overlay: REAPERTimeDisplay not found");
        MessageBoxW(nullptr,
                    L"找不到 REAPER 的时间标尺窗口 (REAPERTimeDisplay)。\n"
                    L"请确认时间标尺可见，然后重试。",
                    L"GP-MeasureDrag", MB_OK | MB_ICONWARNING);
        return;
    }

    WNDCLASSEXW wc = {0};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = OverlayProc;
    wc.hInstance     = g_hInst;
    wc.lpszClassName = kOverlayClass;
    wc.hCursor       = LoadCursor(nullptr, IDC_SIZEWE);
    RegisterClassExW(&wc);

    RECT rc;
    GetClientRect(g_overlayParent, &rc);

    g_overlay = CreateWindowExW(
        WS_EX_NOACTIVATE, kOverlayClass, L"",
        WS_CHILD | WS_VISIBLE,
        0, 0, (rc.right > 0 ? (int)rc.right : 1), (rc.bottom > 0 ? (int)rc.bottom : 1),
        g_overlayParent, nullptr, g_hInst, nullptr);

    if (!g_overlay) {
        LogMsg("overlay: CreateWindowEx failed");
        return;
    }

    UpdateOverlayRegion();
    InvalidateRect(g_overlay, nullptr, TRUE);
    LogMsg("overlay: created on REAPERTimeDisplay");
}

static void DestroyOverlay()
{
    if (g_overlay && IsWindow(g_overlay)) {
        DestroyWindow(g_overlay);
    }
    g_overlay = nullptr;
    g_overlayParent = nullptr;
    g_overlayDrag = false;
    LogMsg("overlay: destroyed");
}

static void ToggleOverlay()
{
    if (g_overlay && IsWindow(g_overlay)) DestroyOverlay();
    else CreateOverlay();
}

// ============================================================================
//  Panel lifetime
// ============================================================================

static void CreatePanel()
{
    if (g_hwnd) return;

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    // CS_HREDRAW|CS_VREDRAW: without these, resizing only invalidates the newly
    // exposed strip and the old frame stays behind (the "smearing" bug).
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = PanelProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = L"GPMeasureDragPanel";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);

    double a = 0.0, b = 0.0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, &a, &b);
    if (b > a) { A.t0 = a; A.span = b - a; }
    if (A.span <= 0.0) A.span = 16.0;

    g_hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        L"GPMeasureDragPanel",
        L"GP-MeasureDrag  --  拖动小节线重算拍速",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
        120, 120, 1280, 480,
        nullptr, nullptr, g_hInst, nullptr);

    if (!g_hwnd) {
        LogMsg("FAIL: CreateWindowEx");
        return;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    g_visible = true;

    // one-shot diagnostics so a bad tempo map is obvious from the log
    {
        std::vector<TempoPt> tm = GetTempoMap();
        char b[256];
        sprintf_s(b, "view t0=%.4f span=%.4f  tempoMarkers=%d  measureAt(0)=%d",
                  A.t0, A.span, (int)tm.size(), MeasureAtTime(0.0));
        LogMsg(b);
        for (int i = 0; i < (int)tm.size() && i < 8; ++i) {
            sprintf_s(b, "  marker %d: t=%.4f bpm=%.3f %d/%d measure=%d qn=%.4f",
                      i, tm[i].time, tm[i].bpm, tm[i].num, tm[i].den,
                      tm[i].measure, tm[i].qn);
            LogMsg(b);
        }
        for (int m = 1; m <= 5; ++m) {
            sprintf_s(b, "  bar %d -> t=%.4f", m, MeasureStartTime(tm, m));
            LogMsg(b);
        }
    }

    DumpWindowTree();
}

static void TogglePanel()
{
    if (!g_hwnd) {
        CreatePanel();
        return;
    }
    if (g_visible) {
        ShowWindow(g_hwnd, SW_HIDE);
        g_visible = false;
    } else {
        ShowWindow(g_hwnd, SW_SHOW);
        SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        g_visible = true;
    }
}

// ============================================================================
//  Timer
// ============================================================================

static int g_overlayTick = 0;

static void TimerProc()
{
    // keep the timeline handles glued to the bar lines
    if (g_overlay && IsWindow(g_overlay)) {
        if (g_overlayDrag || (++g_overlayTick % 6) == 0) {
            UpdateOverlayRegion();
            InvalidateRect(g_overlay, nullptr, FALSE);
        }
    }

    if (!g_hwnd || !g_visible) return;
    if (!IsWindowVisible(g_hwnd)) return;

    int ps = GetPlayState();
    bool nowPlaying = (ps & 1) != 0;

    // repaint while playing (cursor moves) or while dragging
    if (nowPlaying || A.playing || A.dragging_bar || A.dragging_cursor) {
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
    A.playing = nowPlaying;
}

// ============================================================================
//  Hooks
// ============================================================================

static bool HookCommand2(KbdSectionInfo* sec, int command, int val, int val2,
                         int relmode, HWND hwnd)
{
    // The timeline-overlay experiment is parked: the floating panel is the
    // supported UI (it does not fight REAPER for focus or screen space).
    if (command == g_cmd_id) {
        TogglePanel();
        return true;
    }
    if (command == g_cmd_id_panel) {
        ToggleOverlay();
        return true;
    }
    return false;
}

static bool HookCommand(int command, int flag)
{
    if (command == g_cmd_id) {
        TogglePanel();
        return true;
    }
    if (command == g_cmd_id_panel) {
        ToggleOverlay();
        return true;
    }
    return false;
}

static custom_action_register_t g_action = {
    0,
    "GP_MEASUREDRAG_TOGGLE",
    "GP: Toggle MeasureDrag (floating panel)",
    nullptr
};

static custom_action_register_t g_actionPanel = {
    0,
    "GP_MEASUREDRAG_OVERLAY",
    "GP: Toggle MeasureDrag (timeline handles, experimental)",
    nullptr
};

// ============================================================================
//  Entry point
// ============================================================================

extern "C" REAPER_PLUGIN_DLL_EXPORT int ReaperPluginEntry(
    REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec)
{
    if (!rec) return 0;
    if (rec->caller_version != REAPER_PLUGIN_VERSION) return 0;

    if (REAPERAPI_LoadAPI(rec->GetFunc) != 0) {
        LogMsg("FAIL: REAPERAPI_LoadAPI");
        return 0;
    }
    if (!CountTracks || !GetTrack || !SetTempoTimeSigMarker) {
        LogMsg("FAIL: core API missing");
        return 0;
    }

    g_hInst = hInstance;

    g_cmd_id = rec->Register("custom_action", &g_action);
    if (!g_cmd_id) {
        LogMsg("FAIL: custom_action register");
        return 0;
    }

    g_cmd_id_panel = rec->Register("custom_action", &g_actionPanel);
    LogMsg(("panel action id = " + std::to_string(g_cmd_id_panel)).c_str());

    rec->Register("hookcommand2", (void*)HookCommand2);
    rec->Register("hookcommand",  (void*)HookCommand);
    plugin_register("timer", (void*)TimerProc);

    LogMsg("OK: GP-MeasureDrag loaded");
    return 1;
}
