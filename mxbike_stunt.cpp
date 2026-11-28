#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <mmsystem.h>
#include <cstdio>
#include <cmath>
#include <cstring>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "winmm.lib")

#define IDC_GROUP_MODE      101
#define IDC_RADIO_WHEELIE   102
#define IDC_RADIO_STOPPIE   103
#define IDC_RADIO_THROTTLE  104
#define IDC_LABEL_ANGLE     105
#define IDC_VALUE_ANGLE     106
#define IDC_SLIDER_ANGLE    107
#define IDC_LABEL_LIVE      108
#define IDC_LABEL_HOTKEY    109
#define IDC_LABEL_STATUS    110

#define HID_USAGE_X         0x30
#define HID_USAGE_Y         0x31
#define HID_USAGE_Z         0x32
#define HID_USAGE_RX        0x33

enum VjdStat {
    VJD_STAT_OWN = 0,
    VJD_STAT_FREE = 1,
    VJD_STAT_BUSY = 2,
    VJD_STAT_MISS = 3,
    VJD_STAT_UNKN = 4
};

using pfn_vJoyEnabled = BOOL(__cdecl*)();
using pfn_GetVJDStatus = VjdStat(__cdecl*)(UINT rID);
using pfn_AcquireVJD = BOOL(__cdecl*)(UINT rID);
using pfn_RelinquishVJD = VOID(__cdecl*)(UINT rID);
using pfn_ResetVJD = BOOL(__cdecl*)(UINT rID);
using pfn_SetAxis = BOOL(__cdecl*)(LONG Value, UINT rID, UINT Axis);
using pfn_GetVJDAxisExist = BOOL(__cdecl*)(UINT rID, UINT Axis);
using pfn_GetVJDAxisMax = BOOL(__cdecl*)(UINT rID, UINT Axis, LONG* Max);

struct VJoyBridge {
    HMODULE hDll = nullptr;
    UINT deviceId = 1;
    bool ready = false;
    LONG maxX = 32767;
    LONG maxY = 32767;
    LONG maxZ = 32767;
    LONG maxRX = 32767;

    pfn_vJoyEnabled fnEnabled = nullptr;
    pfn_GetVJDStatus fnStatus = nullptr;
    pfn_AcquireVJD fnAcquire = nullptr;
    pfn_RelinquishVJD fnRelinquish = nullptr;
    pfn_ResetVJD fnReset = nullptr;
    pfn_SetAxis fnSetAxis = nullptr;
    pfn_GetVJDAxisExist fnAxisExist = nullptr;
    pfn_GetVJDAxisMax fnAxisMax = nullptr;

    void Init(UINT id = 1) {
        deviceId = id;
        hDll = LoadLibraryW(L"vJoyInterface.dll");
        if (!hDll) {
            ready = false;
            return;
        }

        fnEnabled    = reinterpret_cast<pfn_vJoyEnabled>(GetProcAddress(hDll, "vJoyEnabled"));
        fnStatus     = reinterpret_cast<pfn_GetVJDStatus>(GetProcAddress(hDll, "GetVJDStatus"));
        fnAcquire    = reinterpret_cast<pfn_AcquireVJD>(GetProcAddress(hDll, "AcquireVJD"));
        fnRelinquish = reinterpret_cast<pfn_RelinquishVJD>(GetProcAddress(hDll, "RelinquishVJD"));
        fnReset      = reinterpret_cast<pfn_ResetVJD>(GetProcAddress(hDll, "ResetVJD"));
        fnSetAxis    = reinterpret_cast<pfn_SetAxis>(GetProcAddress(hDll, "SetAxis"));
        fnAxisExist  = reinterpret_cast<pfn_GetVJDAxisExist>(GetProcAddress(hDll, "GetVJDAxisExist"));
        fnAxisMax    = reinterpret_cast<pfn_GetVJDAxisMax>(GetProcAddress(hDll, "GetVJDAxisMax"));

        if (!fnEnabled || !fnStatus || !fnAcquire || !fnSetAxis || !fnEnabled()) {
            Shutdown();
            return;
        }

        VjdStat st = fnStatus(deviceId);
        if (st != VJD_STAT_FREE && st != VJD_STAT_OWN) {
            Shutdown();
            return;
        }

        if (!fnAcquire(deviceId)) {
            Shutdown();
            return;
        }

        if (fnReset) fnReset(deviceId);
        fnGetMax(HID_USAGE_X, maxX);
        fnGetMax(HID_USAGE_Y, maxY);
        fnGetMax(HID_USAGE_Z, maxZ);
        fnGetMax(HID_USAGE_RX, maxRX);
        ready = true;
    }

    bool fnGetMax(UINT axis, LONG& outMax) {
        outMax = 32767;
        if (fnAxisExist && !fnAxisExist(deviceId, axis)) return false;
        LONG m = 0;
        if (fnAxisMax && fnAxisMax(deviceId, axis, &m) && m > 0) {
            outMax = m;
        }
        return true;
    }

    void SendAxes(float throttle, float frontBrake, float rearBrake, float leanFB) {
        if (!ready || !fnSetAxis) return;

        auto toAxis = [](float norm01, LONG maxVal) -> LONG {
            if (norm01 < 0.0f) norm01 = 0.0f;
            if (norm01 > 1.0f) norm01 = 1.0f;
            return static_cast<LONG>(norm01 * static_cast<float>(maxVal));
        };

        auto toBipolarAxis = [](float normSigned, LONG maxVal) -> LONG {
            if (normSigned < -1.0f) normSigned = -1.0f;
            if (normSigned > 1.0f) normSigned = 1.0f;
            float u = (normSigned + 1.0f) * 0.5f;
            return static_cast<LONG>(u * static_cast<float>(maxVal));
        };

        fnSetAxis(toAxis(throttle, maxX), deviceId, HID_USAGE_X);
        fnSetAxis(toBipolarAxis(leanFB, maxY), deviceId, HID_USAGE_Y);
        fnSetAxis(toAxis(rearBrake, maxZ), deviceId, HID_USAGE_Z);
        fnSetAxis(toAxis(frontBrake, maxRX), deviceId, HID_USAGE_RX);
    }

    void Shutdown() {
        if (ready && fnRelinquish) {
            fnRelinquish(deviceId);
        }
        ready = false;
        if (hDll) {
            FreeLibrary(hDll);
            hDll = nullptr;
        }
    }
};

enum StuntMode {
    MODE_WHEELIE = 1,
    MODE_STOPPIE = 2,
    MODE_THROTTLE_LEAN = 3
};

struct PluginState {
    int mode = MODE_WHEELIE;
    int targetAngle = 45;
    bool visible = true;
    bool running = true;

    bool joyConnected = false;
    float joyAxisX = 0.0f;
    float joyAxisY = 0.0f;
    float joyAxisZ = 0.0f;
    DWORD joyButtons = 0;

    float pitchDeg = 0.0f;
    float speedMs = 0.0f;
    float prevPitchDeg = 0.0f;
    float integralErr = 0.0f;

    float outThrottle = 0.0f;
    float outFrontBrake = 0.0f;
    float outRearBrake = 0.0f;
    float outLeanFB = 0.0f;
    bool controlActive = false;
};

static PluginState g_state;
static VJoyBridge g_vjoy;
static HWND g_hwnd = nullptr;
static HINSTANCE g_hInst = nullptr;
static HANDLE g_uiThread = nullptr;
static HHOOK g_kbHook = nullptr;

#pragma pack(push, 1)
struct SPluginsBikeData_t {
    int m_iRPM;
    float m_fEngineTemperature;
    float m_fWaterTemperature;
    int m_iGear;
    float m_fFuel;
    float m_fSpeedometer;
    float m_fPosX, m_fPosY, m_fPosZ;
    float m_fVelocityX, m_fVelocityY, m_fVelocityZ;
    float m_fAccelerationX, m_fAccelerationY, m_fAccelerationZ;
    float m_aafRot[3][3];
    float m_fYaw, m_fPitch, m_fRoll;
    float m_fYawVelocity, m_fPitchVelocity, m_fRollVelocity;
    float m_afSuspLength[2];
    float m_afSuspVelocity[2];
    float m_fSteer;
    float m_fThrottle;
    float m_fFrontBrake;
    float m_fRearBrake;
    float m_fClutch;
    float m_afWheelSpeed[2];
    int m_aiWheelMaterial[2];
    float m_fSteerTorque;
    float m_fRiderLRLean;
    float m_fRiderFBLean;
    float m_fRiderUDLean;
};
#pragma pack(pop)

static float ClampFloat(float v, float mn, float mx) {
    if (v < mn) return mn;
    if (v > mx) return mx;
    return v;
}

static void PollPhysicalJoystick() {
    JOYINFOEX ji{};
    ji.dwSize = sizeof(ji);
    ji.dwFlags = JOY_RETURNALL;

    MMRESULT res = joyGetPosEx(JOYSTICKID1, &ji);
    if (res != JOYERR_NOERROR) {
        g_state.joyConnected = false;
        g_state.joyAxisX = 0.0f;
        g_state.joyAxisY = 0.0f;
        g_state.joyAxisZ = 0.0f;
        g_state.joyButtons = 0;
        return;
    }

    g_state.joyConnected = true;
    g_state.joyAxisX = ClampFloat((static_cast<float>(ji.dwXpos) - 32767.5f) / 32767.5f, -1.0f, 1.0f);
    g_state.joyAxisY = ClampFloat((static_cast<float>(ji.dwYpos) - 32767.5f) / 32767.5f, -1.0f, 1.0f);
    g_state.joyAxisZ = ClampFloat(static_cast<float>(ji.dwZpos) / 65535.0f, 0.0f, 1.0f);
    g_state.joyButtons = ji.dwButtons;
}

static void StepStuntController(float dt) {
    if (dt <= 0.0005f || dt > 0.1f) dt = 0.01f;

    PollPhysicalJoystick();

    bool joyEngage = g_state.joyConnected && ((g_state.joyButtons & 0x0003) != 0);
    bool keyEngage = ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) ||
                     ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);

    bool active = joyEngage || keyEngage;
    g_state.controlActive = active;

    if (!active) {
        g_state.outThrottle = 0.0f;
        g_state.outFrontBrake = 0.0f;
        g_state.outRearBrake = 0.0f;
        g_state.outLeanFB = 0.0f;
        g_state.integralErr = 0.0f;
        g_state.prevPitchDeg = g_state.pitchDeg;
        g_vjoy.SendAxes(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    float joyTrimDeg = g_state.joyConnected ? (-g_state.joyAxisY * 15.0f) : 0.0f;
    float targetDeg = ClampFloat(static_cast<float>(g_state.targetAngle) + joyTrimDeg, 0.0f, 90.0f);

    float pitchRate = (g_state.pitchDeg - g_state.prevPitchDeg) / dt;
    g_state.prevPitchDeg = g_state.pitchDeg;

    if (g_state.mode == MODE_WHEELIE) {
        float err = targetDeg - g_state.pitchDeg;
        g_state.integralErr = ClampFloat(g_state.integralErr + err * dt, -20.0f, 20.0f);
        float cmd = 0.045f * err + 0.012f * g_state.integralErr - 0.015f * pitchRate;

        g_state.outLeanFB = -1.0f;
        g_state.outFrontBrake = 0.0f;
        if (cmd >= 0.0f) {
            g_state.outThrottle = ClampFloat(0.20f + cmd, 0.0f, 1.0f);
            g_state.outRearBrake = 0.0f;
        } else {
            g_state.outThrottle = 0.0f;
            g_state.outRearBrake = ClampFloat(-cmd * 1.2f, 0.0f, 0.80f);
        }
    }
    else if (g_state.mode == MODE_STOPPIE) {
        float targetNose = -targetDeg;
        float err = g_state.pitchDeg - targetNose;
        g_state.integralErr = ClampFloat(g_state.integralErr + err * dt, -20.0f, 20.0f);
        float cmd = 0.040f * err + 0.010f * g_state.integralErr + 0.012f * pitchRate;

        g_state.outLeanFB = 1.0f;
        g_state.outThrottle = 0.0f;
        g_state.outRearBrake = 0.0f;
        g_state.outFrontBrake = ClampFloat(0.30f + cmd, 0.0f, 0.90f);
    }
    else if (g_state.mode == MODE_THROTTLE_LEAN) {
        g_state.outThrottle = ClampFloat(targetDeg / 90.0f, 0.0f, 1.0f);
        g_state.outLeanFB = -1.0f;
        g_state.outFrontBrake = 0.0f;
        g_state.outRearBrake = 0.0f;
    }

    g_vjoy.SendAxes(g_state.outThrottle, g_state.outFrontBrake, g_state.outRearBrake, g_state.outLeanFB);
}

static void RefreshUiControls() {
    if (!g_hwnd) return;
    CheckRadioButton(g_hwnd, IDC_RADIO_WHEELIE, IDC_RADIO_THROTTLE,
                     IDC_RADIO_WHEELIE + (g_state.mode - 1));
    SendDlgItemMessageW(g_hwnd, IDC_SLIDER_ANGLE, TBM_SETPOS, TRUE, g_state.targetAngle);

    wchar_t degBuf[16];
    swprintf_s(degBuf, L"%d°", g_state.targetAngle);
    SetDlgItemTextW(g_hwnd, IDC_VALUE_ANGLE, degBuf);
}

static void UpdateLiveTelemetryLabel() {
    if (!g_hwnd || !g_state.visible) return;
    wchar_t liveBuf[96];
    swprintf_s(liveBuf, L"Угол: %.1f° | Цель: %d° | vJoy: %s",
               g_state.pitchDeg,
               g_state.targetAngle,
               g_vjoy.ready ? L"OK" : L"OFF");
    SetDlgItemTextW(g_hwnd, IDC_LABEL_LIVE, liveBuf);
}

static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kb->vkCode == VK_F9) {
            PostMessageW(g_hwnd, WM_APP + 10, 0, 0);
        } else if (kb->vkCode == '1') {
            g_state.mode = MODE_WHEELIE;
            PostMessageW(g_hwnd, WM_APP + 11, 0, 0);
        } else if (kb->vkCode == '2') {
            g_state.mode = MODE_STOPPIE;
            PostMessageW(g_hwnd, WM_APP + 11, 0, 0);
        } else if (kb->vkCode == '3') {
            g_state.mode = MODE_THROTTLE_LEAN;
            PostMessageW(g_hwnd, WM_APP + 11, 0, 0);
        }
    }
    return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
}

static HFONT g_fontRegular = nullptr;
static HFONT g_fontBold = nullptr;
static HBRUSH g_brushBg = nullptr;

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_brushBg = CreateSolidBrush(RGB(255, 255, 255));
        g_fontRegular = CreateFontW(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        g_fontBold = CreateFontW(15, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

        auto applyFont = [](HWND ctrl, HFONT f) {
            SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
        };

        HWND grp = CreateWindowExW(0, L"BUTTON", L"Режим",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            10, 8, 290, 92, hwnd, reinterpret_cast<HMENU>(IDC_GROUP_MODE), g_hInst, nullptr);
        applyFont(grp, g_fontBold);

        HWND r1 = CreateWindowExW(0, L"BUTTON", L"1 — держать вилли",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
            22, 28, 260, 20, hwnd, reinterpret_cast<HMENU>(IDC_RADIO_WHEELIE), g_hInst, nullptr);
        HWND r2 = CreateWindowExW(0, L"BUTTON", L"2 — держать стоппи",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            22, 50, 260, 20, hwnd, reinterpret_cast<HMENU>(IDC_RADIO_STOPPIE), g_hInst, nullptr);
        HWND r3 = CreateWindowExW(0, L"BUTTON", L"3 — только газ + наклон",
            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
            22, 72, 260, 20, hwnd, reinterpret_cast<HMENU>(IDC_RADIO_THROTTLE), g_hInst, nullptr);
        applyFont(r1, g_fontRegular);
        applyFont(r2, g_fontRegular);
        applyFont(r3, g_fontRegular);

        HWND lblAng = CreateWindowExW(0, L"STATIC", L"Угол наклона:",
            WS_CHILD | WS_VISIBLE,
            12, 108, 130, 20, hwnd, reinterpret_cast<HMENU>(IDC_LABEL_ANGLE), g_hInst, nullptr);
        HWND valAng = CreateWindowExW(0, L"STATIC", L"45°",
            WS_CHILD | WS_VISIBLE | SS_RIGHT,
            225, 108, 70, 20, hwnd, reinterpret_cast<HMENU>(IDC_VALUE_ANGLE), g_hInst, nullptr);
        applyFont(lblAng, g_fontBold);
        applyFont(valAng, g_fontBold);

        HWND slider = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
            WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS,
            10, 129, 290, 28, hwnd, reinterpret_cast<HMENU>(IDC_SLIDER_ANGLE), g_hInst, nullptr);
        SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 90));
        SendMessageW(slider, TBM_SETTICFREQ, 10, 0);
        SendMessageW(slider, TBM_SETPOS, TRUE, g_state.targetAngle);

        HWND lblLive = CreateWindowExW(0, L"STATIC", L"Угол: 0.0° | Цель: 45° | vJoy: OFF",
            WS_CHILD | WS_VISIBLE,
            12, 160, 290, 18, hwnd, reinterpret_cast<HMENU>(IDC_LABEL_LIVE), g_hInst, nullptr);
        HWND lblF9 = CreateWindowExW(0, L"STATIC", L"F9 — скрыть/показать",
            WS_CHILD | WS_VISIBLE,
            12, 178, 285, 18, hwnd, reinterpret_cast<HMENU>(IDC_LABEL_HOTKEY), g_hInst, nullptr);
        HWND lblSt = CreateWindowExW(0, L"STATIC", L"Клавиши 1 / 2 / 3 тест регулировки ручки",
            WS_CHILD | WS_VISIBLE,
            12, 196, 295, 18, hwnd, reinterpret_cast<HMENU>(IDC_LABEL_STATUS), g_hInst, nullptr);
        applyFont(lblLive, g_fontRegular);
        applyFont(lblF9, g_fontRegular);
        applyFont(lblSt, g_fontRegular);

        CheckRadioButton(hwnd, IDC_RADIO_WHEELIE, IDC_RADIO_THROTTLE, IDC_RADIO_WHEELIE);
        SetTimer(hwnd, 1, 50, nullptr);
        return 0;
    }

    case WM_TIMER:
        if (wParam == 1) {
            UpdateLiveTelemetryLabel();
        }
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(255, 255, 255));
        SetTextColor(hdc, RGB(20, 20, 20));
        return reinterpret_cast<LRESULT>(g_brushBg);
    }

    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == IDC_RADIO_WHEELIE) g_state.mode = MODE_WHEELIE;
        else if (id == IDC_RADIO_STOPPIE) g_state.mode = MODE_STOPPIE;
        else if (id == IDC_RADIO_THROTTLE) g_state.mode = MODE_THROTTLE_LEAN;
        return 0;
    }

    case WM_HSCROLL: {
        HWND slider = GetDlgItem(hwnd, IDC_SLIDER_ANGLE);
        if (reinterpret_cast<HWND>(lParam) == slider) {
            g_state.targetAngle = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
            wchar_t degBuf[16];
            swprintf_s(degBuf, L"%d°", g_state.targetAngle);
            SetDlgItemTextW(hwnd, IDC_VALUE_ANGLE, degBuf);
            UpdateLiveTelemetryLabel();
        }
        return 0;
    }

    case WM_APP + 10:
        g_state.visible = !g_state.visible;
        ShowWindow(hwnd, g_state.visible ? SW_SHOWNOACTIVATE : SW_HIDE);
        return 0;

    case WM_APP + 11:
        RefreshUiControls();
        return 0;

    case WM_CLOSE:
        g_state.visible = false;
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, 1);
        if (g_fontRegular) DeleteObject(g_fontRegular);
        if (g_fontBold) DeleteObject(g_fontBold);
        if (g_brushBg) DeleteObject(g_brushBg);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static DWORD WINAPI UiThread(LPVOID) {
    INITCOMMONCONTROLSEX icex{};
    icex.dwSize = sizeof(icex);
    icex.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icex);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(255, 255, 255));
    wc.lpszClassName = L"MXBikeStuntPluginWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"MX Bike Stunt",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        8, 8, 322, 260,
        nullptr, nullptr, g_hInst, nullptr
    );

    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, g_hInst, 0);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_kbHook) {
        UnhookWindowsHookEx(g_kbHook);
        g_kbHook = nullptr;
    }
    if (wc.hbrBackground) DeleteObject(wc.hbrBackground);
    return 0;
}

extern "C" {

__declspec(dllexport) const char* GetModID() {
    return "mxbikes";
}

__declspec(dllexport) int GetModDataVersion() {
    return 9;
}

__declspec(dllexport) int GetInterfaceVersion() {
    return 9;
}

__declspec(dllexport) int Startup(char* _szSavePath) {
    g_vjoy.Init(1);
    if (!g_uiThread) {
        g_state.running = true;
        g_uiThread = CreateThread(nullptr, 0, UiThread, nullptr, 0, nullptr);
    }
    return 0;
}

__declspec(dllexport) void Shutdown() {
    g_state.running = false;
    if (g_hwnd) {
        PostMessageW(g_hwnd, WM_DESTROY, 0, 0);
    }
    if (g_uiThread) {
        WaitForSingleObject(g_uiThread, 2000);
        CloseHandle(g_uiThread);
        g_uiThread = nullptr;
    }
    g_vjoy.Shutdown();
}

__declspec(dllexport) void RunTelemetry(void* _pData, int _iDataSize, int _iState, float _fTime) {
    if (_pData && _iDataSize >= static_cast<int>(sizeof(SPluginsBikeData_t))) {
        const auto* bike = static_cast<const SPluginsBikeData_t*>(_pData);
        g_state.pitchDeg = bike->m_fPitch * 57.29578f;
        g_state.speedMs = bike->m_fSpeedometer;
    }
    StepStuntController(0.01f);
}

__declspec(dllexport) int GetControllerData(float* _afAxes, int* _aiButtons) {
    if (!_afAxes) return 0;
    if (g_state.controlActive) {
        _afAxes[0] = g_state.outThrottle;
        _afAxes[1] = g_state.outFrontBrake;
        _afAxes[2] = g_state.outRearBrake;
        _afAxes[3] = g_state.outLeanFB;
    } else {
        _afAxes[0] = 0.0f;
        _afAxes[1] = 0.0f;
        _afAxes[2] = 0.0f;
        _afAxes[3] = 0.0f;
    }
    return 1;
}

}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_hInst = hModule;
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}
