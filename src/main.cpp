// Game Library: every Steam, Epic, Xbox, BlueStacks and home-made game in one small native window.
//
//   "Game Library.exe"            open it, or bring the open window to the front
//   "Game Library.exe" --dry-run  clicks only show what would start
#include "library.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstring>

using std::wstring;

const wchar_t APP[] = L"Game Library", FRAME_CLASS[] = L"GameLibraryFrame", GRID_CLASS[] = L"GameLibraryGrid",
              TOAST_CLASS[] = L"GameLibraryToast";
const COLORREF BG = RGB(18, 22, 20), RAISED = RGB(28, 34, 31), LINE = RGB(45, 53, 49), TEXT = RGB(230, 234, 230),
               MUTED = RGB(155, 166, 159), GO = RGB(143, 214, 165), GO_INK = RGB(13, 33, 21), WARN = RGB(233, 196, 106);
enum { SEARCH = 100, SORT, RESCAN, INSTALLED, ADD, TAB };  // TAB + 0..4
enum { COVER_DOWNLOADED = WM_APP + 1, COVER_LOADED, DRIVES_READY };
enum { TOAST_TIMER = 1, GLIDE_TIMER, FREE_TIMER };
const int TAB_COUNT = 5;
const wchar_t* const TABS[TAB_COUNT] = {L"All", L"Steam", L"Steam Family", L"Epic", L"This PC"};
const wchar_t* const STORES[] = {L"Steam", L"Epic", L"Xbox", L"BlueStacks", L"This PC"};  // by enum Store
const wchar_t* const SORTS[] = {L"Recently played", L"Most played", L"Name"};

HINSTANCE app;
HWND frame, grid, search, toast, buttons[ADD - SORT + 1 + TAB_COUNT];  // by control id, from SORT
HFONT font, fontBold, fontTitle, fontSmall;
HBRUSH bgBrush, raisedBrush;
int dpi = 96;
bool dryRun;
wstring dataDir;

Library library;                  // everything on show
std::vector<Game> driveGames;     // the part that the drive search found
bool searching, searchAgain;
std::vector<int> shown;           // indexes into library.games, in display order
int tab, sorting, counts[TAB_COUNT];
bool installedOnly;
bool keyboard;  // the selected card is marked only once the keyboard is used
int scrollY, glideTo = -1, hover = -1, selected = -1;  // glideTo: where a smooth scroll is heading, -1 if none
wstring toastText;

HWND button(int id) { return buttons[id - SORT]; }

int px(int n) { return MulDiv(n, dpi, 96); }

// Windows functions that are missing from the MinGW headers, or too heavy to load at start-up.
template <class F> F entry(const wchar_t* dll, const char* name) {
    HMODULE module = LoadLibraryW(dll);
    return module ? (F)(void*)GetProcAddress(module, name) : nullptr;
}

// ---------- drawing helpers ----------

Gdiplus::Color plus(COLORREF c) { return Gdiplus::Color(GetRValue(c), GetGValue(c), GetBValue(c)); }

void roundPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    path.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    path.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    path.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    path.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    path.CloseFigure();
}

void roundRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    roundPath(path, r.left + .5f, r.top + .5f, r.right - r.left - 1.f, r.bottom - r.top - 1.f, (float)px(radius));
    Gdiplus::SolidBrush brush(plus(fill));
    g.FillPath(&brush, &path);
    if (border != fill) {
        Gdiplus::Pen pen(plus(border), 1.f);
        g.DrawPath(&pen, &path);
    }
}

void outline(HDC dc, RECT r, COLORREF color) {
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float w = (float)px(2);
    Gdiplus::GraphicsPath path;
    roundPath(path, r.left + w / 2, r.top + w / 2, r.right - r.left - w, r.bottom - r.top - w, (float)px(7));
    Gdiplus::Pen pen(plus(color), w);
    g.DrawPath(&pen, &path);
}

void text(HDC dc, const wstring& s, RECT r, HFONT f, COLORREF color, UINT format) {
    SelectObject(dc, f);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, format | DT_NOPREFIX);
}

int textWidth(const wstring& s, HFONT f) {
    HDC dc = GetDC(frame);
    HGDIOBJ old = SelectObject(dc, f);
    SIZE size;
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &size);
    SelectObject(dc, old);
    ReleaseDC(frame, dc);
    return size.cx;
}

// ---------- covers ----------

wstring downloadedCover(const Game& g) { return dataDir + L"\\covers\\" + wide(g.id) + L".jpg"; }

// Scale a picture down by averaging the pixels under each new one. Much faster than GDI+ at the same quality.
bool shrink(Gdiplus::Bitmap& source, float left, float top, float step, BYTE* out, int stride, int coverW, int coverH) {
    const int sw = source.GetWidth(), sh = source.GetHeight();
    Gdiplus::BitmapData in;
    Gdiplus::Rect all(0, 0, sw, sh);
    if (source.LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat24bppRGB, &in) != Gdiplus::Ok) return false;
    std::vector<float> sum(coverW * 3);
    for (int y = 0; y < coverH; y++) {
        const float y0 = top + y * step, y1 = std::min((float)sh, y0 + step);
        std::fill(sum.begin(), sum.end(), 0.f);
        for (int sy = (int)y0; sy < y1; sy++) {
            const float weight = std::min(y1, sy + 1.f) - std::max(y0, (float)sy);
            const BYTE* line = (const BYTE*)in.Scan0 + sy * in.Stride;
            for (int x = 0; x < coverW; x++) {
                const float x0 = left + x * step, x1 = std::min((float)sw, x0 + step);
                float b = 0, g = 0, r = 0;
                for (int sx = (int)x0; sx < x1; sx++) {
                    const float w = std::min(x1, sx + 1.f) - std::max(x0, (float)sx);
                    const BYTE* p = line + sx * 3;
                    b += p[0] * w, g += p[1] * w, r += p[2] * w;
                }
                sum[x * 3] += b * weight, sum[x * 3 + 1] += g * weight, sum[x * 3 + 2] += r * weight;
            }
        }
        BYTE* to = out + y * stride;
        const float area = 1 / (step * step);
        for (int i = 0; i < coverW * 3; i++) to[i] = (BYTE)std::min(255.f, sum[i] * area + .5f);
    }
    source.UnlockBits(&in);
    return true;
}

HBITMAP coverBitmap(int w, int h, void** bits) {
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    return CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, bits, nullptr, 0);
}

void blankCard(HDC dc, int w, int h) {
    RECT all = {0, 0, w, h};
    HBRUSH back = CreateSolidBrush(BG);
    FillRect(dc, &all, back);
    DeleteObject(back);
    roundRect(dc, all, 8, RAISED, RAISED);
}

// For a program without a cover: its icon on a plain card. Null if it has no icon either.
HBITMAP programCard(const Game& g, int w, int h) {
    typedef UINT(WINAPI * Extract)(LPCWSTR, int, int, int, HICON*, UINT*, UINT, UINT);
    static const auto extract = entry<Extract>(L"user32.dll", "PrivateExtractIconsW");
    const int size = px(96);
    HICON icon = nullptr;
    if (g.path.empty() || !extract || extract(g.path.c_str(), 0, size, size, &icon, nullptr, 1, 0) == 0xFFFFFFFF || !icon)
        return nullptr;
    void* bits;
    HBITMAP out = coverBitmap(w, h, &bits);
    if (out) {
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, out);
        blankCard(dc, w, h);
        DrawIconEx(dc, (w - size) / 2, (h - size) / 2, icon, size, size, 0, nullptr, DI_NORMAL);
        SelectObject(dc, old);
        DeleteDC(dc);
    }
    DestroyIcon(icon);
    return out;
}

// Decode a cover once at exactly the size it is shown, with rounded corners baked in.
HBITMAP loadCover(const Game& g, int coverW, int coverH) {
    wstring path = g.cover;
    if (path.empty() && g.store != LOCAL) path = downloadedCover(g);
    if (path.empty() || !isFile(path)) return programCard(g, coverW, coverH);
    Gdiplus::Bitmap source(path.c_str());
    if (source.GetLastStatus() != Gdiplus::Ok || !source.GetWidth() || !source.GetHeight())
        return programCard(g, coverW, coverH);

    void* bits;
    HBITMAP out = coverBitmap(coverW, coverH, &bits);
    if (!out) return nullptr;

    const int stride = (coverW * 3 + 3) & ~3;
    if (g.icon) {  // a small square picture: centre it on a plain card
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(dc, out);
        const int size = coverW * 3 / 5;
        {
            blankCard(dc, coverW, coverH);
            Gdiplus::Graphics to(dc);
            to.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            to.DrawImage(&source, (coverW - size) / 2, (coverH - size) / 2, size, size);
        }
        SelectObject(dc, old);
        DeleteDC(dc);
        return out;
    }
    // The middle of the picture, in the shape of a cover.
    const float sw = (float)source.GetWidth(), sh = (float)source.GetHeight();
    const float zoom = std::max(coverW / sw, coverH / sh), cw = coverW / zoom, ch = coverH / zoom;
    if (zoom < 1) {
        if (!shrink(source, (sw - cw) / 2, (sh - ch) / 2, 1 / zoom, (BYTE*)bits, stride, coverW, coverH)) return DeleteObject(out), nullptr;
    } else {
        Gdiplus::Bitmap target(coverW, coverH, stride, PixelFormat24bppRGB, (BYTE*)bits);
        Gdiplus::Graphics to(&target);
        to.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        to.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::ImageAttributes edges;
        edges.SetWrapMode(Gdiplus::WrapModeTileFlipXY);
        to.DrawImage(&source, Gdiplus::RectF(0, 0, (float)coverW, (float)coverH), (sw - cw) / 2, (sh - ch) / 2, cw, ch,
                     Gdiplus::UnitPixel, &edges);
    }

    // Dim and fade games that are not installed, and round the corners into the background.
    const float radius = (float)px(8);
    const int back[] = {GetBValue(BG), GetGValue(BG), GetRValue(BG)};
    for (int y = 0; y < coverH; y++) {
        BYTE* p = (BYTE*)bits + y * stride;
        const float dy = std::max(radius - y - .5f, y + .5f - (coverH - radius));
        for (int x = 0; x < coverW; x++, p += 3) {
            if (!g.installed) {
                const int grey = (p[0] * 29 + p[1] * 150 + p[2] * 77) >> 8;
                for (int c = 0; c < 3; c++) p[c] = (BYTE)((grey * 84 + p[c] * 69) >> 8);  // 45% colour at 60% light
            }
            if (dy <= 0) continue;
            const float dx = std::max(radius - x - .5f, x + .5f - (coverW - radius));
            if (dx <= 0) continue;
            const float inside = std::max(0.f, std::min(1.f, radius - sqrtf(dx * dx + dy * dy) + .5f));
            for (int c = 0; c < 3; c++) p[c] = (BYTE)(p[c] * inside + back[c] * (1 - inside));
        }
    }
    return out;
}

// Covers are decoded on a second thread, so scrolling never waits for one.
struct Cover { HBITMAP picture; int width; };  // no picture: the game's name is shown instead
struct CoverJob { std::string key; Game game; int w, h; HBITMAP result; };

std::map<std::string, Cover> covers;  // the rows on screen and one row either side
std::set<std::string> wanted;         // the same rows, as of the last paint
CRITICAL_SECTION coverLock;           // guards the three below
std::vector<CoverJob> coverJobs;      // most urgent first
std::string coverInWork;
bool coverThread;

// Changes whenever the picture would, so a rescan keeps covers that are still right.
std::string coverKey(const Game& g) { return g.id + (g.installed ? "|1|" : "|0|") + narrow(g.cover); }

DWORD WINAPI loadCovers(void*) {
    for (;;) {
        EnterCriticalSection(&coverLock);
        coverInWork.clear();
        if (coverJobs.empty()) {
            coverThread = false;
            LeaveCriticalSection(&coverLock);
            return 0;
        }
        auto* job = new CoverJob(std::move(coverJobs.front()));
        coverJobs.erase(coverJobs.begin());
        coverInWork = job->key;
        LeaveCriticalSection(&coverLock);
        job->result = loadCover(job->game, job->w, job->h);
        if (!PostMessageW(frame, COVER_LOADED, 0, (LPARAM)job)) {
            DeleteObject(job->result);
            delete job;
        }
    }
}

// Replaces the waiting list, so covers that were scrolled past are not loaded for nothing.
void requestCovers(std::vector<CoverJob> jobs) {
    EnterCriticalSection(&coverLock);
    jobs.erase(std::remove_if(jobs.begin(), jobs.end(), [](const CoverJob& j) { return j.key == coverInWork; }), jobs.end());
    coverJobs.swap(jobs);
    if (!coverJobs.empty() && !coverThread) {
        HANDLE thread = CreateThread(nullptr, 256 << 10, loadCovers, nullptr, 0, nullptr);
        coverThread = thread != nullptr;
        if (thread) CloseHandle(thread);
    }
    LeaveCriticalSection(&coverLock);
}

void dropCovers() {
    requestCovers({});
    for (auto& c : covers) DeleteObject(c.second.picture);
    covers.clear();
    wanted.clear();
}

struct Download { wstring file; std::vector<std::string> urls; };

// Covers missing on disk are fetched once by Windows' own curl, so no network code loads here.
DWORD WINAPI downloadCovers(void* arg) {
    auto* jobs = (std::vector<Download>*)arg;
    wchar_t system[MAX_PATH];
    GetSystemDirectoryW(system, MAX_PATH);
    const wstring curl = wstring(system) + L"\\curl.exe";
    for (const Download& job : *jobs)
        for (const std::string& url : job.urls) {
            if (url.compare(0, 8, "https://") || url.find_first_of("\"\\ ") != std::string::npos) continue;
            wstring part = job.file + L".part";
            wstring command = L"\"" + curl + L"\" -fsSL --proto =https --max-time 20 --max-filesize 20000000 -o \"" +
                              part + L"\" \"" + wide(url) + L"\"";
            STARTUPINFOW start = {sizeof(start)};
            PROCESS_INFORMATION process;
            if (!CreateProcessW(curl.c_str(), &command[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr,
                                &start, &process)) break;
            WaitForSingleObject(process.hProcess, 30000);
            DWORD code = 1;
            GetExitCodeProcess(process.hProcess, &code);
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            if (code == 0 && MoveFileExW(part.c_str(), job.file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                PostMessageW(frame, COVER_DOWNLOADED, 0, 0);
                break;
            }
            DeleteFileW(part.c_str());
        }
    delete jobs;
    return 0;
}

void fetchMissingCovers() {
    static std::set<std::string> asked;
    auto* jobs = new std::vector<Download>;
    for (const Game& g : library.games)
        if (g.cover.empty() && !g.urls.empty() && !isFile(downloadedCover(g)) && asked.insert(g.id).second)
            jobs->push_back({downloadedCover(g), g.urls});
    HANDLE thread = jobs->empty() ? nullptr : CreateThread(nullptr, 64 << 10, downloadCovers, jobs, 0, nullptr);
    if (thread) CloseHandle(thread);
    else delete jobs;
}

// ---------- messages at the bottom ----------

void say(const wstring& message) {
    toastText = message;
    RECT r;
    GetClientRect(frame, &r);
    int w = std::min((int)r.right - px(32), textWidth(message, fontBold) + px(36)), h = px(38);
    SetWindowPos(toast, HWND_TOP, (r.right - w) / 2, r.bottom - h - px(24), w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(toast, nullptr, TRUE);
    SetTimer(frame, TOAST_TIMER, 4000, nullptr);
}

LRESULT CALLBACK toastProc(HWND w, UINT m, WPARAM a, LPARAM b) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        SetDCBrushColor(dc, TEXT);
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        InflateRect(&r, -px(12), 0);
        text(dc, toastText, r, fontBold, BG, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        EndPaint(w, &ps);
        return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

// ---------- starting games ----------

wstring settingsFile() { return dataDir + L"\\settings.ini"; }

bool run(wstring command, const wchar_t* folder = nullptr) {
    STARTUPINFOW info = {sizeof(info)};
    PROCESS_INFORMATION process;
    if (!CreateProcessW(nullptr, &command[0], nullptr, nullptr, FALSE, 0, nullptr, folder, &info, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

// Programs are started directly rather than through the Windows shell, which would stay loaded in this process.
void start(const Game& g) {
    const wstring store = STORES[g.store];
    wchar_t windows[MAX_PATH];
    GetWindowsDirectoryW(windows, MAX_PATH);
    const wstring explorer = wstring(L"\"") + windows + L"\\explorer.exe\" ";

    wstring command;
    if (g.store == XBOX) command = explorer + wide(g.uri);
    else if (g.store == LOCAL) command = L"\"" + g.path + L"\"";
    else if (g.store == BLUESTACKS) command = L"\"" + g.path + L"\" " + wide(g.uri);
    else command = launchCommand(g.uri);
    if (command.empty()) return say(store + L" is not set up on this PC. Install it, then try again.");
    if (g.store == LOCAL && !isFile(g.path)) return say(g.title + L" is no longer at " + g.path);
    if (dryRun) return say(L"Would run: " + (g.store == LOCAL ? g.path : wide(g.uri)));

    AllowSetForegroundWindow(ASFW_ANY);
    bool ok;
    if (g.store == LOCAL) {
        const wstring folder = g.path.substr(0, g.path.find_last_of(L'\\'));
        const wchar_t* dot = wcsrchr(g.path.c_str(), L'.');
        // Pages and other files, and programs that need admin rights, are opened as a double-click would.
        const bool program = dot && (!lstrcmpiW(dot, L".exe") || !lstrcmpiW(dot, L".bat") || !lstrcmpiW(dot, L".cmd"));
        ok = (program && run(command, folder.c_str())) || run(explorer + command);
    } else {
        ok = run(command);
    }
    if (!ok) return say(L"Could not start " + (g.store == LOCAL ? g.title : store) + L". Open it yourself, then try again.");
    if (g.store != STEAM && g.store != EPIC) {  // no store keeps track of these
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const long long t = (((long long)now.dwHighDateTime << 32 | now.dwLowDateTime) - 116444736000000000LL) / 10000000;
        WritePrivateProfileStringW(L"played", wide(g.id).c_str(), wide(num(t)).c_str(), settingsFile().c_str());
    }
    say(!g.installed ? L"Opening the " + store + L" install window for " + g.title
        : g.store == LOCAL ? L"Starting " + g.title : L"Starting " + g.title + L" in " + store);
}

// ---------- grid of games ----------

struct Layout { int columns, cardW, coverH, rowH, margin, gap, top, contentH, viewH; };

Layout layout() {
    RECT r;
    GetClientRect(grid, &r);
    Layout l;
    l.margin = px(28);
    l.gap = px(18);
    l.top = px(20);
    int room = std::max((int)r.right - 2 * l.margin, px(100));
    l.columns = std::max(1, (room + l.gap) / (px(156) + l.gap));
    l.cardW = (room - (l.columns - 1) * l.gap) / l.columns;
    l.coverH = l.cardW * 3 / 2;
    l.rowH = l.coverH + px(74);
    l.contentH = l.top + ((int)shown.size() + l.columns - 1) / l.columns * l.rowH + px(16);
    l.viewH = r.bottom;
    return l;
}

RECT cardRect(const Layout& l, int i) {
    int x = l.margin + i % l.columns * (l.cardW + l.gap), y = l.top + i / l.columns * l.rowH - scrollY;
    return {x, y, x + l.cardW, y + l.rowH - px(18)};
}

int cardAt(int x, int y) {
    Layout l = layout();
    for (int i = std::max(0, (y + scrollY - l.top) / l.rowH * l.columns); i < (int)shown.size(); i++) {
        RECT r = cardRect(l, i);
        POINT p = {x, y};
        if (PtInRect(&r, p)) return i;
        if (r.top > y) break;
    }
    return -1;
}

void repaintCard(int i) {
    if (i < 0) return;
    RECT r = cardRect(layout(), i);
    InvalidateRect(grid, &r, FALSE);
}

void scrollTo(int y) {
    Layout l = layout();
    y = std::max(0, std::min(y, l.contentH - l.viewH));
    SCROLLINFO s = {sizeof(s), SIF_RANGE | SIF_PAGE | SIF_POS, 0, l.contentH - 1, (UINT)l.viewH, y, 0};
    SetScrollInfo(grid, SB_VERT, &s, TRUE);
    if (y == scrollY) return;
    scrollY = y;
    // The whole view is redrawn in one step. Moving what is on screen and then filling the gap showed as flicker.
    InvalidateRect(grid, nullptr, FALSE);
}

void jumpTo(int y) {
    KillTimer(grid, GLIDE_TIMER);
    glideTo = -1;
    scrollTo(y);
}

double milliseconds() {
    LARGE_INTEGER now, per;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&per);
    return now.QuadPart * 1000.0 / per.QuadPart;
}

double glideY, glideTime;

// Scroll smoothly, unless animations are turned off in Windows.
void glide(int y) {
    BOOL animate = TRUE;
    SystemParametersInfoW(0x1042 /* SPI_GETCLIENTAREAANIMATION */, 0, &animate, 0);
    if (!animate) return jumpTo(y);
    Layout l = layout();
    y = std::max(0, std::min(y, l.contentH - l.viewH));
    if (y == scrollY && glideTo < 0) return;
    if (glideTo < 0) {
        glideY = scrollY;
        glideTime = milliseconds();
        SetTimer(grid, GLIDE_TIMER, 10, nullptr);
    }
    glideTo = y;
    hover = -1;
}

int heading() { return glideTo >= 0 ? glideTo : scrollY; }

void glideStep() {
    const double now = milliseconds();
    glideY = glideTo + (glideY - glideTo) * exp((glideTime - now) / 55);
    glideTime = now;
    const bool there = fabs(glideY - glideTo) < 1;
    const int y = there ? glideTo : (int)lround(glideY);
    if (there) {
        jumpTo(y);
        POINT p;  // the pointer is now over another card
        GetCursorPos(&p);
        if (WindowFromPoint(p) == grid) {
            ScreenToClient(grid, &p);
            SendMessageW(grid, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
        }
    } else {
        scrollTo(y);
    }
}

void select(int i) {
    if (shown.empty()) return;
    repaintCard(selected);
    selected = std::max(0, std::min(i, (int)shown.size() - 1));
    Layout l = layout();
    RECT r = cardRect(l, selected);
    OffsetRect(&r, 0, scrollY - heading());
    if (r.top < px(8)) glide(heading() + r.top - px(8));
    else if (r.bottom > l.viewH) glide(heading() + std::min((int)r.bottom - l.viewH, (int)r.top - px(8)));
    repaintCard(selected);
}

wstring played(int minutes) {
    if (!minutes) return L"";
    return L" \u00b7 " + (minutes < 60 ? wide(num(minutes)) + L" min" : wide(num((minutes + 30) / 60)) + L" h");
}

void paintCard(HDC dc, const Layout& l, int i) {
    const Game& g = library.games[shown[i]];
    RECT r = cardRect(l, i), cover = {r.left, r.top, r.right, r.top + l.coverH};
    auto it = covers.find(coverKey(g));
    if (it != covers.end() && it->second.picture) {
        HDC from = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(from, it->second.picture);
        const int w = it->second.width;
        if (w == l.cardW) {
            BitBlt(dc, r.left, r.top, w, l.coverH, from, 0, 0, SRCCOPY);
        } else {  // the window is being resized: stretch until the right size is ready
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchBlt(dc, r.left, r.top, l.cardW, l.coverH, from, 0, 0, w, w * 3 / 2, SRCCOPY);
        }
        SelectObject(from, old);
        DeleteDC(from);
    } else {
        roundRect(dc, cover, 8, RAISED, RAISED);
        RECT t = cover;
        InflateRect(&t, -px(12), -px(24));
        if (it != covers.end()) text(dc, g.title, t, font, MUTED, DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
    }
    bool focused = keyboard && i == selected && GetFocus() == grid;
    if (i == hover || focused) {
        RECT pill = {cover.left + px(8), cover.bottom - px(42), cover.right - px(8), cover.bottom - px(8)};
        COLORREF fill = g.installed ? GO : TEXT;
        roundRect(dc, pill, 6, fill, fill);
        text(dc, g.installed ? L"Play" : L"Install", pill, fontBold, g.installed ? GO_INK : BG,
             DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (focused) outline(dc, cover, GO);

    RECT name = {r.left, cover.bottom + px(8), r.right, cover.bottom + px(28)};
    text(dc, g.title, name, fontBold, TEXT, DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT meta = {r.left, name.bottom, r.right, name.bottom + px(20)};
    wstring from = !g.family.empty() ? L"From " + g.family : STORES[g.store];
    text(dc, from + played(g.minutes), meta, fontSmall, MUTED, DT_SINGLELINE | DT_END_ELLIPSIS);
}

bool scrollingUp;
HDC bufferDC;
HBITMAP bufferBitmap;
int bufferW, bufferH;

// Kept only while things move: a timer frees it shortly after the last paint.
void freeBuffer() {
    KillTimer(grid, FREE_TIMER);
    DeleteDC(bufferDC);
    DeleteObject(bufferBitmap);
    bufferDC = nullptr;
    bufferBitmap = nullptr;
}

void paintGrid() {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(grid, &ps);
    Layout l = layout();
    RECT all;
    GetClientRect(grid, &all);
    if (bufferDC && (bufferW != all.right || bufferH != all.bottom)) freeBuffer();
    if (!bufferDC) {
        bufferW = all.right;
        bufferH = all.bottom;
        bufferDC = CreateCompatibleDC(screen);
        bufferBitmap = CreateCompatibleBitmap(screen, std::max(1, bufferW), std::max(1, bufferH));
        SelectObject(bufferDC, bufferBitmap);
    }
    SetTimer(grid, FREE_TIMER, 1000, nullptr);

    // Draw everything out of sight, then show it in one step.
    HDC dc = bufferDC;
    FillRect(dc, &ps.rcPaint, bgBrush);
    const int count = (int)shown.size();
    const int first = std::min(count, std::max(0, (scrollY - l.top) / l.rowH * l.columns));
    const int last = std::max(first, std::min(count, ((scrollY + l.viewH - l.top) / l.rowH + 1) * l.columns));
    for (int i = first; i < last; i++) {
        RECT r = cardRect(l, i), hit;
        if (IntersectRect(&hit, &r, &ps.rcPaint)) paintCard(dc, l, i);
    }
    if (shown.empty()) {
        RECT r = {0, px(60), all.right, px(100)};
        text(dc, library.games.empty() ? L"No games found." : L"No games match. Clear the search or pick another tab.",
             r, font, MUTED, DT_CENTER | DT_SINGLELINE);
    }
    BitBlt(screen, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top,
           dc, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
    EndPaint(grid, &ps);

    // Keep the covers on screen plus the next row in both directions, and nothing else. Ask for the missing ones.
    static int lastY;
    if (scrollY != lastY) scrollingUp = scrollY < lastY, lastY = scrollY;
    const int before = std::max(0, first - l.columns), after = std::min(count, last + l.columns);
    std::vector<int> order;
    for (int i = first; i < last; i++) order.push_back(i);
    for (int part = 0; part < 2; part++)
        if ((part == 0) == scrollingUp) for (int i = first - 1; i >= before; i--) order.push_back(i);
        else for (int i = last; i < after; i++) order.push_back(i);
    std::vector<CoverJob> missing;
    wanted.clear();
    for (int i : order) {
        const Game& g = library.games[shown[i]];
        std::string key = coverKey(g);
        auto have = covers.find(key);
        if (have == covers.end() || (have->second.picture && have->second.width != l.cardW))
            missing.push_back({key, g, l.cardW, l.coverH, nullptr});
        wanted.insert(std::move(key));
    }
    for (auto c = covers.begin(); c != covers.end();)
        if (wanted.count(c->first)) ++c;
        else DeleteObject(c->second.picture), c = covers.erase(c);
    requestCovers(std::move(missing));
}

void coverLoaded(CoverJob* job) {
    if (wanted.count(job->key)) {
        Cover& c = covers[job->key];
        DeleteObject(c.picture);
        c = {job->result, job->w};
        for (int i = 0; i < (int)shown.size(); i++)
            if (library.games[shown[i]].id == job->game.id) repaintCard(i);
    } else {
        DeleteObject(job->result);
    }
    delete job;
}

void cardMenu(int i, POINT at);

LRESULT CALLBACK gridProc(HWND w, UINT m, WPARAM a, LPARAM b) {
    static int wheel;
    switch (m) {
        case WM_PAINT: paintGrid(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            jumpTo(scrollY);
            InvalidateRect(w, nullptr, FALSE);
            return 0;
        case WM_VSCROLL: {
            SCROLLINFO s = {sizeof(s), SIF_TRACKPOS};
            GetScrollInfo(w, SB_VERT, &s);
            int page = layout().viewH * 9 / 10;
            switch (LOWORD(a)) {
                case SB_LINEUP: glide(heading() - px(60)); break;
                case SB_LINEDOWN: glide(heading() + px(60)); break;
                case SB_PAGEUP: glide(heading() - page); break;
                case SB_PAGEDOWN: glide(heading() + page); break;
                case SB_THUMBTRACK: case SB_THUMBPOSITION: jumpTo(s.nTrackPos); break;
            }
            return 0;
        }
        case WM_MOUSEWHEEL: {
            wheel += GET_WHEEL_DELTA_WPARAM(a) * px(110);
            int by = wheel / WHEEL_DELTA;
            wheel -= by * WHEEL_DELTA;
            if (by) glide(heading() - by);
            return 0;
        }
        case WM_TIMER:
            if (a == GLIDE_TIMER && glideTo >= 0) glideStep();
            if (a == FREE_TIMER) freeBuffer();
            return 0;
        case WM_MOUSEMOVE: {
            if (glideTo >= 0) return 0;  // settles when the scrolling does
            int now = cardAt(GET_X_LPARAM(b), GET_Y_LPARAM(b));
            if (now != hover) {
                repaintCard(hover);
                repaintCard(hover = now);
                TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, w, 0};
                TrackMouseEvent(&t);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            repaintCard(hover);
            hover = -1;
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(b) != HTCLIENT) break;
            SetCursor(LoadCursorW(nullptr, hover >= 0 ? (LPCWSTR)IDC_HAND : (LPCWSTR)IDC_ARROW));
            return TRUE;
        case WM_LBUTTONUP: {
            int i = cardAt(GET_X_LPARAM(b), GET_Y_LPARAM(b));
            if (i >= 0) start(library.games[shown[i]]);
            return 0;
        }
        case WM_CONTEXTMENU: {
            POINT p = {GET_X_LPARAM(b), GET_Y_LPARAM(b)}, inside = p;
            ScreenToClient(w, &inside);
            int i = cardAt(inside.x, inside.y);
            if (p.x == -1 && p.y == -1 && selected >= 0) {  // opened with the keyboard
                RECT r = cardRect(layout(), i = selected);
                p = {r.left + px(20), r.top + px(20)};
                ClientToScreen(w, &p);
            }
            cardMenu(i, p);
            return 0;
        }
        case WM_SETFOCUS:
            if (selected < 0) selected = 0;
            // fall through
        case WM_KILLFOCUS: repaintCard(selected < (int)shown.size() ? selected : -1); return 0;
        case WM_GETDLGCODE: return a == VK_TAB ? 0 : DLGC_WANTALLKEYS;
        case WM_KEYDOWN: {
            if (!keyboard) {
                keyboard = true;
                repaintCard(selected);
                if (a == VK_RETURN) return 0;  // show what Enter would start before starting it
            }
            int columns = layout().columns, rows = std::max(1, layout().viewH / layout().rowH);
            switch (a) {
                case VK_LEFT: select(selected - 1); return 0;
                case VK_RIGHT: select(selected + 1); return 0;
                case VK_UP: if (selected >= columns) select(selected - columns); return 0;
                case VK_DOWN: select(selected + columns); return 0;
                case VK_PRIOR: select(selected - rows * columns); return 0;
                case VK_NEXT: select(selected + rows * columns); return 0;
                case VK_HOME: select(0); return 0;
                case VK_END: select((int)shown.size() - 1); return 0;
                case VK_RETURN:
                    if (selected >= 0 && selected < (int)shown.size() && !(b & 1 << 30)) start(library.games[shown[selected]]);
                    return 0;
            }
            break;
        }
        case WM_CHAR:  // typing anywhere searches
            if (a > ' ') {
                SetFocus(search);
                int end = GetWindowTextLengthW(search);
                SendMessageW(search, EM_SETSEL, end, end);
                if (a != '/') SendMessageW(search, WM_CHAR, a, b);
            }
            return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

// ---------- which games are shown ----------

// "pokemon" finds "Pokémon" and "dont starve" finds "Don't Starve".
wstring plain(const wstring& s) {
    wchar_t folded[512];
    int n = FoldStringW(MAP_COMPOSITE, s.c_str(), (int)s.size(), folded, 512);
    wstring out;
    for (int i = 0; i < n; i++)
        if (folded[i] == ' ' || IsCharAlphaNumericW(folded[i])) out += folded[i];
    if (!out.empty()) CharLowerBuffW(&out[0], (DWORD)out.size());
    return out;
}

bool inTab(const Game& g, int t) {
    switch (t) {
        case 0: return true;
        case 1: return g.store == STEAM && g.family.empty();
        case 2: return !g.family.empty();
        case 3: return g.store == EPIC;
        default: return g.store != STEAM && g.store != EPIC;
    }
}

bool byName(const Game& a, const Game& b) {
    return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, a.title.c_str(), -1, b.title.c_str(), -1) == CSTR_LESS_THAN;
}

void refresh(bool toTop) {
    wchar_t typed[200];
    GetWindowTextW(search, typed, 200);
    std::vector<wstring> words;
    wstring query = plain(typed) + L" ";
    for (size_t at = 0, end; (end = query.find(L' ', at)) != wstring::npos; at = end + 1)
        if (end > at) words.push_back(query.substr(at, end - at));

    shown.clear();
    std::fill(counts, counts + TAB_COUNT, 0);
    for (int i = 0; i < (int)library.games.size(); i++) {
        const Game& g = library.games[i];
        if (installedOnly && !g.installed) continue;
        wstring title = words.empty() ? L"" : plain(g.title);
        if (!std::all_of(words.begin(), words.end(), [&](const wstring& w) { return title.find(w) != wstring::npos; })) continue;
        for (int t = 0; t < TAB_COUNT; t++) counts[t] += inTab(g, t);
        if (inTab(g, tab)) shown.push_back(i);
    }
    std::sort(shown.begin(), shown.end(), [](int x, int y) {
        const Game &a = library.games[x], &b = library.games[y];
        if (sorting == 0 && a.lastPlayed != b.lastPlayed) return a.lastPlayed > b.lastPlayed;
        if (sorting == 0 && a.installed != b.installed) return a.installed;
        if (sorting == 1 && a.minutes != b.minutes) return a.minutes > b.minutes;
        return byName(a, b);
    });
    hover = -1;
    if (toTop) scrollY = 0, selected = shown.empty() ? -1 : 0;
    selected = std::min(selected, (int)shown.size() - 1);
    jumpTo(scrollY);
    InvalidateRect(grid, nullptr, FALSE);
}

// ---------- frame ----------

int headerHeight() { return px(100) + (int)library.warnings.size() * px(22); }

void arrange() {
    RECT r;
    GetClientRect(frame, &r);
    int right = r.right - px(28), y = px(16), h = px(34);
    HDWP d = BeginDeferWindowPos(12);
    auto place = [&](HWND w, int x, int top, int width, int height) {
        d = DeferWindowPos(d, w, nullptr, x, top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    };
    int rescan = px(76), sort = px(150), box = px(220);
    place(button(RESCAN), right - rescan, y, rescan, h);
    place(button(SORT), right - rescan - px(10) - sort, y, sort, h);
    int line = px(20);  // the edit control sits inside a painted box
    place(search, right - rescan - sort - box - px(20) + px(12), y + (h - line) / 2, box - px(24), line);
    int x = px(28), top = px(58);
    for (int t = 0; t < TAB_COUNT; t++) {
        int w = textWidth(TABS[t], font) + textWidth(L" 00", font) + px(24);
        place(button(TAB + t), x, top, w, px(32));
        x += w + px(4);
    }
    int check = textWidth(L"Installed only", font) + px(34);
    place(button(INSTALLED), right - check, top, check, px(32));
    int add = textWidth(L"Add game", font) + px(24);
    place(button(ADD), right - check - px(14) - add, top, add, px(32));
    place(grid, 0, headerHeight(), r.right, r.bottom - headerHeight());
    EndDeferWindowPos(d);
    InvalidateRect(frame, nullptr, FALSE);
}

void paintFrame() {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(frame, &ps);
    RECT r;
    GetClientRect(frame, &r);
    FillRect(dc, &ps.rcPaint, bgBrush);
    RECT box;
    GetWindowRect(search, &box);
    MapWindowPoints(nullptr, frame, (POINT*)&box, 2);
    box = {box.left - px(12), px(16), box.right + px(12), px(50)};
    roundRect(dc, box, 6, RAISED, GetFocus() == search ? GO : LINE);

    int titleW = textWidth(APP, fontTitle);
    RECT title = {px(28), px(16), px(28) + titleW, px(50)};
    text(dc, APP, title, fontTitle, TEXT, DT_VCENTER | DT_SINGLELINE);
    int here = (int)std::count_if(library.games.begin(), library.games.end(), [](const Game& g) { return g.installed; });
    RECT count = {title.right + px(12), px(18), box.left - px(12), px(50)};
    const wstring total = wide(num(library.games.size())) + L" games", full = total + L", " + wide(num(here)) + L" installed";
    text(dc, textWidth(full, font) <= count.right - count.left ? full : total, count, font, MUTED, DT_VCENTER | DT_SINGLELINE);
    RECT warning = {px(28), px(94), r.right - px(28), px(116)};
    for (const wstring& w : library.warnings) {
        text(dc, w, warning, font, WARN, DT_SINGLELINE | DT_END_ELLIPSIS);
        OffsetRect(&warning, 0, px(22));
    }
    RECT rule = {0, headerHeight() - 1, r.right, headerHeight()};
    SetDCBrushColor(dc, LINE);
    FillRect(dc, &rule, (HBRUSH)GetStockObject(DC_BRUSH));
    EndPaint(frame, &ps);
}

void paintButton(const DRAWITEMSTRUCT& d) {
    RECT r = d.rcItem;
    FillRect(d.hDC, &r, bgBrush);
    const int id = d.CtlID;
    const bool down = d.itemState & ODS_SELECTED, focus = (d.itemState & ODS_FOCUS) && !(d.itemState & 0x0200 /* ODS_NOFOCUSRECT */);
    if (id == INSTALLED) {
        RECT box = {r.left + px(2), (r.bottom - px(16)) / 2, r.left + px(18), (r.bottom + px(16)) / 2};
        roundRect(d.hDC, box, 3, installedOnly ? GO : RAISED, installedOnly ? GO : MUTED);
        if (installedOnly) {
            Gdiplus::Graphics g(d.hDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen pen(plus(GO_INK), (float)px(2));
            Gdiplus::Point tick[] = {{box.left + px(4), box.top + px(8)}, {box.left + px(7), box.top + px(11)},
                                     {box.left + px(12), box.top + px(5)}};
            g.DrawLines(&pen, tick, 3);
        }
        RECT t = {r.left + px(27), r.top, r.right, r.bottom};
        text(d.hDC, L"Installed only", t, font, TEXT, DT_VCENTER | DT_SINGLELINE);
    } else if (id >= TAB) {
        const int t = id - TAB;
        if (t == tab) roundRect(d.hDC, r, 6, RAISED, RAISED);
        RECT name = {r.left + px(12), r.top, r.right, r.bottom};
        text(d.hDC, TABS[t], name, font, t == tab ? TEXT : MUTED, DT_VCENTER | DT_SINGLELINE);
        name.left += textWidth(wstring(TABS[t]) + L" ", font);
        text(d.hDC, wide(num(counts[t])), name, font, MUTED, DT_VCENTER | DT_SINGLELINE);
    } else {
        roundRect(d.hDC, r, 6, down ? LINE : RAISED, LINE);
        if (id == SORT) {
            RECT t = {r.left + px(12), r.top, r.right - px(26), r.bottom};
            text(d.hDC, SORTS[sorting], t, font, TEXT, DT_VCENTER | DT_SINGLELINE);
            Gdiplus::Graphics g(d.hDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            Gdiplus::Pen pen(plus(MUTED), (float)px(3) / 2);
            int x = r.right - px(22), y = r.bottom / 2 - px(2);
            Gdiplus::Point arrow[] = {{x, y}, {x + px(5), y + px(5)}, {x + px(10), y}};
            g.DrawLines(&pen, arrow, 3);
        } else {
            text(d.hDC, id == ADD ? L"Add game" : L"Rescan", r, font, TEXT, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }
    if (focus) outline(d.hDC, r, GO);
}

void repaintButtons() {
    for (HWND b : buttons) InvalidateRect(b, nullptr, FALSE);
}

// Show a new scan if anything changed.
void show(Library& fresh) {
    if (fresh.games == library.games && fresh.warnings == library.warnings) return;
    std::swap(library, fresh);
    refresh(false);
    arrange();
    repaintButtons();
    fetchMissingCovers();
}

struct Search { std::vector<std::wstring> skip; std::vector<Game> found; };

DWORD WINAPI searchDrives(void* arg) {
    auto* s = (Search*)arg;
    scanDrives(s->found, gameDrives(), s->skip, dataDir);
    if (!PostMessageW(frame, DRIVES_READY, 0, (LPARAM)s)) delete s;
    return 0;
}

// When a game was last started from here, for games no store keeps track of.
void recallPlayed(Game& g) {
    g.lastPlayed = GetPrivateProfileIntW(L"played", wide(g.id).c_str(), 0, settingsFile().c_str());
}

// The stores take a moment, so they are read here; the drives are searched in the background.
void rescan() {
    Library fresh;
    scanSteam(fresh);
    scanEpic(fresh);
    const size_t others = fresh.games.size();
    scanBlueStacks(fresh, dataDir);
    for (size_t i = others; i < fresh.games.size(); i++) recallPlayed(fresh.games[i]);
    if (searching) {
        searchAgain = true;
    } else {
        auto* s = new Search;
        s->skip = fresh.folders;
        wchar_t self[MAX_PATH];
        GetModuleFileNameW(nullptr, self, MAX_PATH);
        s->skip.push_back(self);
        HANDLE thread = CreateThread(nullptr, 256 << 10, searchDrives, s, 0, nullptr);
        searching = thread != nullptr;
        if (thread) CloseHandle(thread);
        else delete s;
    }
    fresh.games.insert(fresh.games.end(), driveGames.begin(), driveGames.end());
    show(fresh);
}

void drivesReady(Search* s) {
    searching = false;
    for (Game& g : s->found) recallPlayed(g);
    driveGames.swap(s->found);
    delete s;
    Library fresh;
    fresh.warnings = library.warnings;
    for (const Game& g : library.games)
        if (g.store != XBOX && g.store != LOCAL) fresh.games.push_back(g);
    fresh.games.insert(fresh.games.end(), driveGames.begin(), driveGames.end());
    show(fresh);
    if (searchAgain) searchAgain = false, rescan();
}

// ---------- adding and removing the user's own games ----------

void addGame(const wstring& path) {
    MyGames mine = MyGames::load(dataDir);
    mine.add(path);
    mine.save(dataDir);
}

// Files dropped on the window. Read directly: the usual helper would load the Windows shell.
void dropped(HGLOBAL drop) {
    struct Files { DWORD offset; POINT at; BOOL nonClient, isWide; };
    int added = 0;
    if (auto* files = (Files*)GlobalLock(drop)) {
        if (files->isWide)
            for (auto* p = (const wchar_t*)((BYTE*)files + files->offset); *p; p += wcslen(p) + 1)
                if (isFile(p)) addGame(p), added++;
        GlobalUnlock(drop);
    }
    GlobalFree(drop);
    if (!added) return say(L"Drop a game's program, page or shortcut here, not a folder.");
    rescan();
    say(added == 1 ? L"Game added" : wide(num(added)) + L" games added");
}

// The file picker needs a lot of memory, so it runs in a second, short-lived copy of this program.
void openPicker() {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    AllowSetForegroundWindow(ASFW_ANY);
    run(L"\"" + wstring(self) + L"\" --add");
}

int pickGame() {
    wchar_t path[1024] = L"";
    OPENFILENAMEW o = {sizeof(o)};
    o.hwndOwner = FindWindowW(FRAME_CLASS, nullptr);
    o.lpstrFilter = L"Games\0*.exe;*.html;*.htm;*.lnk;*.url;*.bat;*.cmd;*.jar;*.swf\0All files\0*.*\0";
    o.lpstrFile = path;
    o.nMaxFile = 1024;
    o.lpstrTitle = L"Add a game";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_NODEREFERENCELINKS | OFN_HIDEREADONLY;
    typedef BOOL(WINAPI * Pick)(OPENFILENAMEW*);
    auto pick = entry<Pick>(L"comdlg32.dll", "GetOpenFileNameW");
    if (!pick || !pick(&o)) return 0;
    addGame(path);
    PostMessageW(o.hwndOwner, WM_COMMAND, RESCAN, (LPARAM)o.hwndOwner);
    return 0;
}

void cardMenu(int i, POINT at) {
    if (i < 0 || i >= (int)shown.size() || library.games[shown[i]].store != LOCAL) return;
    const wstring path = library.games[shown[i]].path, title = library.games[shown[i]].title;
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, 0, 1, L"Remove from library");
    int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, at.x, at.y, 0, frame, nullptr);
    DestroyMenu(menu);
    if (!chosen) return;
    MyGames mine = MyGames::load(dataDir);
    mine.hide(path);
    mine.save(dataDir);
    rescan();
    say(title + L" removed from the library. Its files were not touched.");
}

void pickTab(int t) {
    tab = t;
    refresh(true);
    repaintButtons();
}

void pickSort() {
    HMENU menu = CreatePopupMenu();
    for (int i = 0; i < 3; i++) AppendMenuW(menu, i == sorting ? MF_CHECKED : 0, i + 1, SORTS[i]);
    RECT r;
    GetWindowRect(button(SORT), &r);
    int chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left, r.bottom + px(4), 0, frame, nullptr);
    DestroyMenu(menu);
    if (!chosen) return;
    sorting = chosen - 1;
    refresh(true);
    repaintButtons();
}

int setting(const wchar_t* name, int fallback) {
    return GetPrivateProfileIntW(L"window", name, fallback, settingsFile().c_str());
}

void saveSettings() {
    WINDOWPLACEMENT p = {sizeof(p)};
    GetWindowPlacement(frame, &p);
    const RECT& r = p.rcNormalPosition;
    const std::pair<const wchar_t*, int> values[] = {
        {L"tab", tab}, {L"sort", sorting}, {L"installed", installedOnly}, {L"left", r.left}, {L"top", r.top},
        {L"width", r.right - r.left}, {L"height", r.bottom - r.top}, {L"maximised", p.showCmd == SW_SHOWMAXIMIZED}};
    for (auto& v : values)
        WritePrivateProfileStringW(L"window", v.first, wide(num(v.second)).c_str(), settingsFile().c_str());
}

LRESULT CALLBACK frameProc(HWND w, UINT m, WPARAM a, LPARAM b) {
    static HWND lastFocus;
    switch (m) {
        case WM_PAINT: paintFrame(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (a == SIZE_MINIMIZED) dropCovers();  // nothing is on screen, so keep nothing
            else arrange();
            return 0;
        case WM_GETMINMAXINFO: ((MINMAXINFO*)b)->ptMinTrackSize = {px(800), px(460)}; return 0;
        case WM_DRAWITEM: paintButton(*(DRAWITEMSTRUCT*)b); return TRUE;
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)a, TEXT);
            SetBkColor((HDC)a, RAISED);
            return (LRESULT)raisedBrush;
        case WM_COMMAND: {
            const int id = LOWORD(a), code = HIWORD(a);
            if (id == SEARCH && code == EN_CHANGE) refresh(true), repaintButtons();
            else if (id == SEARCH && (code == EN_SETFOCUS || code == EN_KILLFOCUS)) {
                RECT header = {0, 0, 10000, px(54)};
                InvalidateRect(w, &header, FALSE);
            } else if (id == IDOK && GetFocus() == search) SetFocus(grid);
            else if (id == IDCANCEL) SetWindowTextW(search, L""), SetFocus(grid);
            else if (code == BN_CLICKED && b) {
                if (id == SORT) pickSort();
                else if (id == RESCAN) rescan(), say(L"Library is up to date");
                else if (id == ADD) openPicker();
                else if (id == INSTALLED) installedOnly = !installedOnly, refresh(true), repaintButtons();
                else if (id >= TAB && id < TAB + TAB_COUNT) pickTab(id - TAB);
            }
            return 0;
        }
        case WM_ACTIVATE:
            if (LOWORD(a) == WA_INACTIVE) lastFocus = GetFocus();
            else {
                SetFocus(lastFocus ? lastFocus : grid);
                if (!HIWORD(a)) rescan();  // picks up installs made while away
            }
            return 0;
        case WM_MOUSEWHEEL: return SendMessageW(grid, m, a, b);
        case WM_TIMER:
            KillTimer(w, TOAST_TIMER);
            ShowWindow(toast, SW_HIDE);
            return 0;
        case COVER_DOWNLOADED:  // forget which covers were missing, so they are looked for again
            for (auto c = covers.begin(); c != covers.end();)
                if (c->second.picture) ++c;
                else c = covers.erase(c);
            InvalidateRect(grid, nullptr, FALSE);
            return 0;
        case COVER_LOADED: coverLoaded((CoverJob*)b); return 0;
        case DRIVES_READY: drivesReady((Search*)b); return 0;
        case WM_DROPFILES: dropped((HGLOBAL)a); return 0;
        case WM_CLOSE: saveSettings(); DestroyWindow(w); return 0;
        case WM_ENDSESSION: if (a) saveSettings(); return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, a, b);
}

// ---------- start-up ----------

void useDarkChrome() {
    typedef HRESULT(WINAPI * SetAttribute)(HWND, DWORD, const void*, DWORD);
    if (auto set = entry<SetAttribute>(L"dwmapi.dll", "DwmSetWindowAttribute")) {
        BOOL dark = TRUE;
        set(frame, 20, &dark, sizeof(dark));  // dark title bar
        set(frame, 35, &BG, sizeof(BG));      // same colour as the window
    }
    typedef HRESULT(WINAPI * SetTheme)(HWND, LPCWSTR, LPCWSTR);
    if (auto set = entry<SetTheme>(L"uxtheme.dll", "SetWindowTheme")) set(grid, L"DarkMode_Explorer", nullptr);
    typedef int(WINAPI * SetAppMode)(int);
    if (auto set = entry<SetAppMode>(L"uxtheme.dll", MAKEINTRESOURCEA(135))) set(2);  // dark menus
}

HFONT makeFont(int size, int weight) {
    return CreateFontW(-px(size), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
}

void makeWindows() {
    WNDCLASSEXW c = {sizeof(c)};
    c.hInstance = app;
    c.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    c.hIcon = LoadIconW(app, MAKEINTRESOURCEW(1));
    c.lpszClassName = FRAME_CLASS;
    c.lpfnWndProc = frameProc;
    RegisterClassExW(&c);
    c.hIcon = nullptr;
    c.lpszClassName = GRID_CLASS;
    c.lpfnWndProc = gridProc;
    RegisterClassExW(&c);
    c.lpszClassName = TOAST_CLASS;
    c.lpfnWndProc = toastProc;
    RegisterClassExW(&c);

    int w = setting(L"width", px(1200)), h = setting(L"height", px(800));
    int x = setting(L"left", CW_USEDEFAULT), y = setting(L"top", CW_USEDEFAULT);
    RECT place = {x, y, x + w, y + h};
    if (x == (int)CW_USEDEFAULT || !MonitorFromRect(&place, MONITOR_DEFAULTTONULL)) x = y = CW_USEDEFAULT;
    frame = CreateWindowExW(WS_EX_ACCEPTFILES, FRAME_CLASS, APP, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, h, nullptr, nullptr, app, nullptr);
    auto child = [](const wchar_t* type, const wchar_t* label, DWORD style, int id) {
        HWND made = CreateWindowExW(0, type, label, WS_CHILD | style, 0, 0, 0, 0, frame, (HMENU)(INT_PTR)id, app, nullptr);
        SendMessageW(made, WM_SETFONT, (WPARAM)font, 0);
        return made;
    };
    const DWORD item = WS_VISIBLE | WS_TABSTOP;
    toast = child(TOAST_CLASS, L"", WS_CLIPSIBLINGS, 0);
    search = child(L"EDIT", L"", item | ES_AUTOHSCROLL, SEARCH);
    SendMessageW(search, EM_SETLIMITTEXT, 100, 0);
    SendMessageW(search, 0x1501 /* EM_SETCUEBANNER */, TRUE, (LPARAM)L"Search games");
    auto add = [&](int id, const wchar_t* label) { buttons[id - SORT] = child(L"BUTTON", label, item | BS_OWNERDRAW, id); };
    add(SORT, L"Sort");
    add(RESCAN, L"Rescan");
    for (int t = 0; t < TAB_COUNT; t++) add(TAB + t, TABS[t]);
    add(ADD, L"Add game");
    add(INSTALLED, L"Installed only");
    grid = child(GRID_CLASS, L"Games", item | WS_VSCROLL | WS_CLIPSIBLINGS, 0);
}

// If a copy is already open, bring its window to the front instead of opening another.
bool showOpenCopy() {
    CreateMutexW(nullptr, FALSE, L"Local\\GameLibraryIsOpen");  // held until this process ends
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    for (int i = 0; i < 50; i++) {  // the other copy may still be starting
        if (HWND open = FindWindowW(FRAME_CLASS, nullptr)) {
            if (IsWindowVisible(open)) {
                if (IsIconic(open)) ShowWindow(open, SW_RESTORE);
                SetForegroundWindow(open);
                return true;
            }
        }
        Sleep(100);
    }
    return true;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR arguments, int show) {
    app = instance;
    dryRun = strstr(arguments, "--dry-run") != nullptr;
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    dataDir = wstring(self, wcsrchr(self, L'\\')) + L"\\data";
    if (strstr(arguments, "--add")) return pickGame();
    if (showOpenCopy()) return 0;
    CreateDirectoryW(dataDir.c_str(), nullptr);
    CreateDirectoryW((dataDir + L"\\covers").c_str(), nullptr);

    HDC screen = GetDC(nullptr);
    dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    ULONG_PTR gdiplus;
    Gdiplus::GdiplusStartupInput input;
    InitializeCriticalSection(&coverLock);
    Gdiplus::GdiplusStartup(&gdiplus, &input, nullptr);
    bgBrush = CreateSolidBrush(BG);
    raisedBrush = CreateSolidBrush(RAISED);
    font = makeFont(14, FW_NORMAL);
    fontBold = makeFont(14, FW_SEMIBOLD);
    fontTitle = makeFont(20, FW_SEMIBOLD);
    fontSmall = makeFont(13, FW_NORMAL);
    tab = std::max(0, std::min(setting(L"tab", 0), TAB_COUNT - 1));
    sorting = std::max(0, std::min(setting(L"sort", 0), 2));
    installedOnly = setting(L"installed", 0) != 0;

    makeWindows();
    useDarkChrome();
    rescan();
    ShowWindow(frame, setting(L"maximised", 0) && show != SW_SHOWMINNOACTIVE ? SW_SHOWMAXIMIZED : show);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_LBUTTONDOWN && keyboard) keyboard = false, InvalidateRect(grid, nullptr, FALSE);
        if (m.message == WM_KEYDOWN) {
            if (m.wParam == VK_TAB) keyboard = true;
            if (m.wParam == VK_F5) { SendMessageW(frame, WM_COMMAND, RESCAN, (LPARAM)frame); continue; }
            if (GetKeyState(VK_CONTROL) < 0 && m.wParam >= '1' && m.wParam < '1' + TAB_COUNT) { pickTab((int)m.wParam - '1'); continue; }
            if (GetKeyState(VK_CONTROL) < 0 && m.wParam == 'F') { SetFocus(search); continue; }
            if (m.hwnd == search && m.wParam == VK_DOWN) { SetFocus(grid); continue; }
        }
        if (IsDialogMessageW(frame, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
