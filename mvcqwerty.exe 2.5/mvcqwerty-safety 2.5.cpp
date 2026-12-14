#include <windows.h>
#include <mmsystem.h>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

constexpr DWORD SAMPLE_RATE = 8000;
constexpr DWORD BUFFER_SAMPLES = 2000;
constexpr int NUM_BUFFERS = 2;
constexpr DWORD PRE_EFFECT_DELAY_MS = 350;  // Cho 0.35 giay ke tu khi cua so hien len
constexpr DWORD SCENE_DURATION_MS = 30000;  // 30 giay moi khuc
constexpr DWORD ESC_HOLD_EXIT_MS = 1000;    // Giu ESC 1 giay de thoat
constexpr int NUM_EFFECTS = 56;            // Tong 56 khuc (case 0 .. 55)

constexpr const char* kAppTitle = "mvcqwerty.exe";
constexpr int ID_BTN_ABORT = 2001;
constexpr int ID_BTN_RETRY = 2002;
constexpr int ID_BTN_IGNORE = 2003;

std::atomic<bool> g_running{true};
std::atomic<int> g_effectIndex{0};

struct BouncingBall {
    float x, y, vx, vy;
    int radius;
    float hue;
};

struct Vec3 {
    float x, y, z;
};

// Ho tro DPI cao tren Windows 10/11 nhung van an toan khi chay tren Windows XP
void enableHighDpiIfSupported() {
    HMODULE hUser32 = GetModuleHandleA("user32.dll");
    if (!hUser32) return;
    using SetProcessDPIAwareFn = BOOL(WINAPI*)();
    auto fn = reinterpret_cast<SetProcessDPIAwareFn>(GetProcAddress(hUser32, "SetProcessDPIAware"));
    if (fn) {
        fn();
    }
}

// Lay kich thuoc man hinh chuan cho ca XP lan Windows 10/11
void getScreenSizeCompat(int& outW, int& outH) {
    outW = GetSystemMetrics(SM_CXSCREEN);
    outH = GetSystemMetrics(SM_CYSCREEN);
    if (outW <= 0) outW = 800;
    if (outH <= 0) outH = 600;
}

// Kiem tra giu phim ESC lien tuc du 1 giay hay chua
bool updateEscHoldExit(DWORD& escHoldStart) {
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
        DWORD now = GetTickCount();
        if (escHoldStart == 0) {
            escHoldStart = now;
        } else if ((now - escHoldStart) >= ESC_HOLD_EXIT_MS) {
            g_running = false;
            return true;
        }
    } else {
        escHoldStart = 0;
    }
    return false;
}

// Chuyen doi he mau HSV sang COLORREF cho GDI
COLORREF hsvToColorRef(float hDeg, float s, float v) {
    float c = v * s;
    float hp = fmodf(hDeg / 60.0f, 6.0f);
    if (hp < 0.0f) hp += 6.0f;
    float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
    float m = v - c;

    float r = 0.0f, g = 0.0f, b = 0.0f;
    if (hp < 1.0f)      { r = c; g = x; }
    else if (hp < 2.0f) { r = x; g = c; }
    else if (hp < 3.0f) { g = c; b = x; }
    else if (hp < 4.0f) { g = x; b = c; }
    else if (hp < 5.0f) { r = x; b = c; }
    else                { r = c; b = x; }

    BYTE rb = static_cast<BYTE>((r + m) * 255.0f);
    BYTE gb = static_cast<BYTE>((g + m) * 255.0f);
    BYTE bb = static_cast<BYTE>((b + m) * 255.0f);
    return RGB(rb, gb, bb);
}

// Kiem tra chuoi co chua chu bi loai bo hay khong
bool containsBlockedText(const char* s) {
    if (!s) return false;
    return (strstr(s, "oxhzulzwrt.exe") != nullptr) ||
           (strstr(s, "pan kcze") != nullptr) ||
           (strstr(s, "Trichloromethane.exe") != nullptr) ||
           (strstr(s, "HE0450-2958.exe") != nullptr) ||
           (strstr(s, "pan koza 2") != nullptr) ||
           (strstr(s, "btfoiuthns.exe") != nullptr) ||
           (strstr(s, "pan koza") != nullptr) ||
           (strstr(s, "Neurozine.exe") != nullptr);
}

// Ve chu an toan: neu gap chu bi loai bo thi bo qua khong ve
void safeDrawTextA(HDC hdc, int x, int y, const char* text) {
    if (!text || containsBlockedText(text)) {
        return;
    }
    TextOutA(hdc, x, y, text, static_cast<int>(strlen(text)));
}

// Ve huy hieu dau X do
void drawRedCrossBadge(HDC hdc, int cx, int cy, int radius) {
    HBRUSH redBrush = CreateSolidBrush(RGB(220, 35, 35));
    HPEN redPen = CreatePen(PS_SOLID, 2, RGB(140, 15, 15));
    HGDIOBJ oldBrush = SelectObject(hdc, redBrush);
    HGDIOBJ oldPen = SelectObject(hdc, redPen);

    Ellipse(hdc, cx - radius, cy - radius, cx + radius, cy + radius);

    int penW = radius / 3;
    if (penW < 2) penW = 2;
    HPEN whitePen = CreatePen(PS_SOLID, penW, RGB(255, 255, 255));
    SelectObject(hdc, whitePen);

    int d = (radius * 5) / 10;
    MoveToEx(hdc, cx - d, cy - d, nullptr);
    LineTo(hdc, cx + d, cy + d);
    MoveToEx(hdc, cx + d, cy - d, nullptr);
    LineTo(hdc, cx - d, cy + d);

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(whitePen);
    DeleteObject(redPen);
    DeleteObject(redBrush);
}

// Cap nhat vi tri va ve 1 qua bong nay quanh man hinh
void updateAndDrawBall(HDC hdc, BouncingBall& b, int w, int h, float hueStep) {
    b.x += b.vx;
    b.y += b.vy;

    if (b.x - b.radius < 0.0f) {
        b.x = static_cast<float>(b.radius);
        b.vx = -b.vx;
    } else if (b.x + b.radius > static_cast<float>(w)) {
        b.x = static_cast<float>(w - b.radius);
        b.vx = -b.vx;
    }

    if (b.y - b.radius < 0.0f) {
        b.y = static_cast<float>(b.radius);
        b.vy = -b.vy;
    } else if (b.y + b.radius > static_cast<float>(h)) {
        b.y = static_cast<float>(h - b.radius);
        b.vy = -b.vy;
    }

    b.hue += hueStep;
    if (b.hue >= 360.0f) b.hue -= 360.0f;
    if (b.hue < 0.0f) b.hue += 360.0f;

    COLORREF col = hsvToColorRef(b.hue, 0.95f, 1.0f);
    HBRUSH hBrush = CreateSolidBrush(col);
    HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
    HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));

    Ellipse(
        hdc,
        static_cast<int>(b.x) - b.radius,
        static_cast<int>(b.y) - b.radius,
        static_cast<int>(b.x) + b.radius,
        static_cast<int>(b.y) + b.radius
    );

    SelectObject(hdc, oldPen);
    SelectObject(hdc, oldBrush);
    DeleteObject(hBrush);
}

// Khuc 3: Keo gian / don khoi mau ngang va doc kieu block smear
void drawBlockSmearEffect(HDC hdc, int w, int h) {
    for (int i = 0; i < 2; ++i) {
        int bx = rand() % (w > 120 ? w - 120 : 1);
        int by = rand() % (h > 120 ? h - 120 : 1);
        int bw = 36 + (rand() % 90);
        int bh = 28 + (rand() % 80);

        COLORREF col = hsvToColorRef(static_cast<float>(rand() % 360), 0.95f, 1.0f);
        HBRUSH hBrush = CreateSolidBrush(col);
        HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
        HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));
        Rectangle(hdc, bx, by, bx + bw, by + bh);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBrush);
        DeleteObject(hBrush);

        int stretchW = bw + 40 + (rand() % 140);
        StretchBlt(hdc, bx, by, stretchW, bh, hdc, bx, by, bw, bh, SRCCOPY);
    }
}

// Ve khoi lap phuong 3D khung day mau do + cac nut dinh tron do
void drawRedWireframeCube(HDC hdc, int centerX, int centerY, float size, float ax, float ay, float az) {
    static const Vec3 baseVerts[8] = {
        {-1.0f, -1.0f, -1.0f}, { 1.0f, -1.0f, -1.0f},
        { 1.0f,  1.0f, -1.0f}, {-1.0f,  1.0f, -1.0f},
        {-1.0f, -1.0f,  1.0f}, { 1.0f, -1.0f,  1.0f},
        { 1.0f,  1.0f,  1.0f}, {-1.0f,  1.0f,  1.0f}
    };

    static const int edges[12][2] = {
        {0, 1}, {1, 2}, {2, 3}, {3, 0},
        {4, 5}, {5, 6}, {6, 7}, {7, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7}
    };

    float cx = cosf(ax), sx = sinf(ax);
    float cy = cosf(ay), sy = sinf(ay);
    float cz = cosf(az), sz = sinf(az);

    POINT proj[8];
    for (int i = 0; i < 8; ++i) {
        float x = baseVerts[i].x;
        float y = baseVerts[i].y;
        float z = baseVerts[i].z;

        float y1 = y * cx - z * sx;
        float z1 = y * sx + z * cx;
        float x1 = x;

        float x2 = x1 * cy + z1 * sy;
        float z2 = -x1 * sy + z1 * cy;
        float y2 = y1;

        float x3 = x2 * cz - y2 * sz;
        float y3 = x2 * sz + y2 * cz;

        float fov = 4.2f;
        float scale = (size * fov) / (fov + z2);

        proj[i].x = centerX + static_cast<int>(x3 * scale);
        proj[i].y = centerY + static_cast<int>(y3 * scale);
    }

    HPEN hRedPen = CreatePen(PS_SOLID, 6, RGB(255, 0, 0));
    HBRUSH hRedBrush = CreateSolidBrush(RGB(255, 0, 0));
    HGDIOBJ oldPen = SelectObject(hdc, hRedPen);
    HGDIOBJ oldBrush = SelectObject(hdc, hRedBrush);

    for (int e = 0; e < 12; ++e) {
        MoveToEx(hdc, proj[edges[e][0]].x, proj[edges[e][0]].y, nullptr);
        LineTo(hdc, proj[edges[e][1]].x, proj[edges[e][1]].y);
    }

    int nodeR = 11;
    for (int i = 0; i < 8; ++i) {
        Ellipse(hdc, proj[i].x - nodeR, proj[i].y - nodeR, proj[i].x + nodeR, proj[i].y + nodeR);
    }

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(hRedBrush);
    DeleteObject(hRedPen);
}

// Khuc 7: Cac da giac dong tam + nhieu ngang nhe
void drawConcentricPolygonsScene(HDC hdc, int w, int h, float& rotAngle) {
    rotAngle += 0.045f;
    int sidesList[] = { 3, 4, 5, 6 };
    int sides = sidesList[rand() % 4];

    int cx = (w > 240) ? (120 + rand() % (w - 240)) : (w / 2);
    int cy = (h > 240) ? (120 + rand() % (h - 240)) : (h / 2);

    for (int ring = 1; ring <= 4; ++ring) {
        float radius = static_cast<float>(ring * 26);
        POINT pts[6];
        for (int i = 0; i < sides; ++i) {
            float a = rotAngle + (2.0f * 3.14159265f * i) / static_cast<float>(sides);
            pts[i].x = cx + static_cast<LONG>(cosf(a) * radius);
            pts[i].y = cy + static_cast<LONG>(sinf(a) * radius);
        }

        COLORREF col = hsvToColorRef(static_cast<float>((ring * 55 + rand() % 40) % 360), 0.9f, 1.0f);
        HPEN hPen = CreatePen(PS_SOLID, 5, col);
        HGDIOBJ oldPen = SelectObject(hdc, hPen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

        Polygon(hdc, pts, sides);

        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(hPen);
    }

    int bandY = rand() % (h > 40 ? h - 40 : 1);
    int shiftX = (rand() % 25) - 12;
    BitBlt(hdc, shiftX, bandY, w, 24, hdc, 0, bandY, SRCCOPY);
}

// Khuc 8: Cac vong cung / dai mau uon song quet ngang man hinh
void drawWaveBandsScene(HDC hdc, int w, int h, float& wavePhase) {
    wavePhase += 0.25f;
    int cx = w / 2 + static_cast<int>(sinf(wavePhase * 0.4f) * (w / 4));
    int cy = h / 2;

    for (int r = 70; r < (w > h ? w : h); r += 80) {
        float hue = fmodf(static_cast<float>(r) * 0.5f + wavePhase * 25.0f, 360.0f);
        HPEN hPen = CreatePen(PS_SOLID, 16, hsvToColorRef(hue, 0.95f, 1.0f));
        HGDIOBJ oldPen = SelectObject(hdc, hPen);
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));

        Arc(hdc, cx - r, cy - r, cx + r, cy + r, cx, cy - r, cx, cy + r);

        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);
        DeleteObject(hPen);
    }

    int sliceY = rand() % (h > 30 ? h - 30 : 1);
    BitBlt(hdc, (rand() % 17) - 8, sliceY, w, 18, hdc, 0, sliceY, SRCCOPY);
}

// Khuc 9: Cum hat cau xoay + dai mau cau vong chuyen sac nhe
void drawSphereClusterScene(HDC hdc, int w, int h, float& sphereAngle, float& bgHue) {
    sphereAngle += 0.06f;
    bgHue += 2.0f;
    if (bgHue >= 360.0f) bgHue -= 360.0f;

    int barH = h / 8;
    if (barH < 24) barH = 24;
    for (int y = 0; y < h; y += barH) {
        COLORREF c = hsvToColorRef(fmodf(bgHue + static_cast<float>(y) * 0.25f, 360.0f), 0.55f, 1.0f);
        HBRUSH hb = CreateSolidBrush(c);
        RECT rc = { 0, y, w, y + barH };
        FillRect(hdc, &rc, hb);
        DeleteObject(hb);
    }

    int centerX = w / 2 + static_cast<int>(cosf(sphereAngle * 0.7f) * (w / 4));
    int centerY = h / 2 + static_cast<int>(sinf(sphereAngle * 0.9f) * (h / 5));
    float radius = 110.0f;

    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(40, 40, 40));
    HBRUSH hDot = CreateSolidBrush(RGB(145, 145, 145));
    HGDIOBJ oldPen = SelectObject(hdc, hPen);
    HGDIOBJ oldBrush = SelectObject(hdc, hDot);

    const int rings = 7;
    const int ptsPerRing = 10;
    for (int i = 0; i < rings; ++i) {
        float phi = (3.14159265f * (i + 1)) / static_cast<float>(rings + 1);
        float sinPhi = sinf(phi);
        float cosPhi = cosf(phi);

        for (int j = 0; j < ptsPerRing; ++j) {
            float theta = sphereAngle + (2.0f * 3.14159265f * j) / static_cast<float>(ptsPerRing);
            float x3 = sinPhi * cosf(theta);
            float z3 = sinPhi * sinf(theta);
            float y3 = cosPhi;

            if (z3 > -0.25f) {
                int px = centerX + static_cast<int>(x3 * radius);
                int py = centerY + static_cast<int>(y3 * radius);
                int dotR = 6 + static_cast<int>((z3 + 1.0f) * 3.0f);
                Ellipse(hdc, px - dotR, py - dotR, px + dotR, py + dotR);
            }
        }
    }

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(hDot);
    DeleteObject(hPen);
}

// Khuc 10: Doi tong mau toan man hinh + keo soc doc nhe + nhieu thanh duoi
void drawColorWashAndVerticalSmear(HDC hdc, int w, int h, float& washHue) {
    static const float hues[] = { 205.0f, 275.0f, 25.0f, 52.0f, 130.0f };
    washHue += 3.0f;
    int idx = (static_cast<int>(washHue) / 25) % 5;

    HBRUSH hTint = CreateSolidBrush(hsvToColorRef(hues[idx], 0.55f, 1.0f));
    HGDIOBJ oldBrush = SelectObject(hdc, hTint);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oldBrush);
    DeleteObject(hTint);

    int colX = rand() % (w > 80 ? w - 80 : 1);
    int colW = 28 + (rand() % 52);
    BitBlt(hdc, colX, (rand() % 17) - 8, colW, h, hdc, colX, 0, SRCCOPY);

    int barH = (h > 48) ? 36 : (h / 4);
    if (barH > 4) {
        BitBlt(hdc, (rand() % 29) - 14, h - barH, w, barH, hdc, 0, h - barH, SRCCOPY);
    }
}

// Khuc 11: Luoi o vuong / vach mau tuong phan + cum hat cau chuyen dong
void drawGridAndDotSphereScene(HDC hdc, int w, int h, float& angle, int& mode) {
    angle += 0.075f;
    if ((rand() % 16) == 0) {
        mode = (mode + 1) % 3;
    }

    COLORREF primaryCol = RGB(0, 175, 65);
    COLORREF secondaryCol = RGB(220, 25, 145);
    if (mode == 1) {
        primaryCol = RGB(220, 25, 145);
        secondaryCol = RGB(0, 175, 65);
    } else if (mode == 2) {
        primaryCol = RGB(25, 110, 220);
        secondaryCol = RGB(230, 180, 20);
    }

    HBRUSH hGridBrush = CreateSolidBrush(primaryCol);
    RECT fullRc = { 0, 0, w, h };
    FillRect(hdc, &fullRc, hGridBrush);
    DeleteObject(hGridBrush);

    int cell = 64;
    HPEN hLinePen = CreatePen(PS_SOLID, 2, RGB(15, 25, 15));
    HGDIOBJ oldPen = SelectObject(hdc, hLinePen);
    for (int x = 0; x < w; x += cell) {
        MoveToEx(hdc, x, 0, nullptr);
        LineTo(hdc, x, h);
    }
    for (int y = 0; y < h; y += cell) {
        MoveToEx(hdc, 0, y, nullptr);
        LineTo(hdc, w, y);
    }
    SelectObject(hdc, oldPen);
    DeleteObject(hLinePen);

    HBRUSH hBandBrush = CreateSolidBrush(secondaryCol);
    int bandY = (h / 3) + static_cast<int>(sinf(angle * 0.8f) * (h / 5));
    RECT bandRc = { 0, bandY, w, bandY + 42 };
    FillRect(hdc, &bandRc, hBandBrush);
    DeleteObject(hBandBrush);

    int cx = w / 2 + static_cast<int>(cosf(angle) * (w / 5));
    int cy = h / 2 + static_cast<int>(sinf(angle * 1.2f) * (h / 5));
    float rad = 95.0f;

    HPEN hDotPen = CreatePen(PS_SOLID, 1, RGB(20, 20, 20));
    HBRUSH hDotBrush = CreateSolidBrush(RGB(130, 130, 130));
    oldPen = SelectObject(hdc, hDotPen);
    HGDIOBJ oldBrush = SelectObject(hdc, hDotBrush);

    for (int i = 0; i < 7; ++i) {
        float phi = (3.14159265f * (i + 1)) / 8.0f;
        for (int j = 0; j < 10; ++j) {
            float theta = angle + (2.0f * 3.14159265f * j) / 10.0f;
            float x3 = sinf(phi) * cosf(theta);
            float z3 = sinf(phi) * sinf(theta);
            float y3 = cosf(phi);
            if (z3 > -0.2f) {
                int px = cx + static_cast<int>(x3 * rad);
                int py = cy + static_cast<int>(y3 * rad);
                int rDot = 5 + static_cast<int>((z3 + 1.0f) * 3.0f);
                Ellipse(hdc, px - rDot, py - rDot, px + rDot, py + rDot);
            }
        }
    }

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(hDotBrush);
    DeleteObject(hDotPen);
}

// Khuc 12: Keo vet ngang sang trai
void drawLeftDriftSmearScene(HDC hdc, int w, int h) {
    int leftW = (w > 180) ? 180 : (w / 2);
    if (leftW > 12) {
        BitBlt(hdc, -8, 0, leftW, h, hdc, 0, 0, SRCCOPY);
    }

    for (int i = 0; i < 4; ++i) {
        int sy = rand() % (h > 36 ? h - 36 : 1);
        int sh = 16 + (rand() % 22);
        int shiftLeft = 10 + (rand() % 26);
        int copyW = (w > 240) ? 240 : (w / 2);
        if (copyW > 16) {
            BitBlt(hdc, -shiftLeft, sy, copyW, sh, hdc, 0, sy, SRCCOPY);
        }
    }
}

// Khuc 13: Tia hoi tu / gap khuc doi xung + cum hat cau ben canh
void drawChevronWarpAndSphereScene(HDC hdc, int w, int h, float& warpPhase) {
    warpPhase += 0.08f;

    int halfW = w / 2;
    int stepY = 48;
    for (int y = 0; y < h; y += stepY) {
        int offset = static_cast<int>(fabsf(static_cast<float>(y - h / 2)) * 0.22f + sinf(warpPhase) * 14.0f);
        if (halfW - offset > 12 && y + stepY <= h) {
            BitBlt(hdc, offset, y, halfW - offset, stepY, hdc, 0, y, SRCCOPY);
            BitBlt(hdc, halfW, y, halfW - offset, stepY, hdc, halfW + offset, y, SRCCOPY);
        }
    }

    int cx = (w * 3) / 4;
    int cy = h / 2 + static_cast<int>(sinf(warpPhase * 0.7f) * (h / 6));
    float rad = 90.0f;

    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(35, 35, 35));
    HBRUSH hBrush = CreateSolidBrush(RGB(140, 140, 140));
    HGDIOBJ oldPen = SelectObject(hdc, hPen);
    HGDIOBJ oldBrush = SelectObject(hdc, hBrush);

    for (int i = 0; i < 7; ++i) {
        float phi = (3.14159265f * (i + 1)) / 8.0f;
        for (int j = 0; j < 9; ++j) {
            float theta = warpPhase + (2.0f * 3.14159265f * j) / 9.0f;
            float x3 = sinf(phi) * cosf(theta);
            float z3 = sinf(phi) * sinf(theta);
            float y3 = cosf(phi);
            if (z3 > -0.15f) {
                int px = cx + static_cast<int>(x3 * rad);
                int py = cy + static_cast<int>(y3 * rad);
                Ellipse(hdc, px - 5, py - 5, px + 5, py + 5);
            }
        }
    }

    SelectObject(hdc, oldBrush);
    SelectObject(hdc, oldPen);
    DeleteObject(hBrush);
    DeleteObject(hPen);
}

// Khuc 14: Dao sac tuong phan + vet ngang duoi day
void drawThermalShiftScene(HDC hdc, int w, int h, int& paletteIdx) {
    if ((rand() % 14) == 0) {
        paletteIdx = (paletteIdx + 1) % 4;
    }

    COLORREF colA = RGB(215, 130, 15);
    COLORREF colB = RGB(135, 95, 225);
    if (paletteIdx == 1) {
        colA = RGB(220, 45, 55);
        colB = RGB(240, 150, 20);
    } else if (paletteIdx == 2) {
        colA = RGB(35, 210, 140);
        colB = RGB(205, 45, 195);
    } else if (paletteIdx == 3) {
        colA = RGB(65, 145, 235);
        colB = RGB(235, 210, 45);
    }

    HBRUSH hBrushA = CreateSolidBrush(colA);
    HGDIOBJ oldBrush = SelectObject(hdc, hBrushA);
    PatBlt(hdc, 0, 0, w, h / 2, PATINVERT);
    SelectObject(hdc, oldBrush);
    DeleteObject(hBrushA);

    HBRUSH hBrushB = CreateSolidBrush(colB);
    oldBrush = SelectObject(hdc, hBrushB);
    PatBlt(hdc, 0, h / 2, w, h - (h / 2), PATINVERT);
    SelectObject(hdc, oldBrush);
    DeleteObject(hBrushB);

    int stripH = (h > 44) ? 32 : (h / 4);
    if (stripH > 4) {
        BitBlt(hdc, (rand() % 25) - 12, h - stripH, w, stripH, hdc, 0, h - stripH, SRCCOPY);
    }
}

// Khuc 15: Uon song dai lon + keo dai ben trai + chen khoi mau o cuoi khuc
void drawWaveTunnelAndIconRibbonScene(HDC hdc, int w, int h, float& phase, int& stepCount) {
    phase += 0.16f;
    ++stepCount;

    int bandH = 72;
    for (int y = 0; y < h; y += bandH) {
        int waveX = static_cast<int>(sinf(phase + static_cast<float>(y) * 0.015f) * 12.0f);
        if (y + bandH <= h) {
            BitBlt(hdc, waveX, y, w, bandH, hdc, 0, y, SRCCOPY);
        }
    }

    int ribbonW = (w > 200) ? 190 : (w / 3);
    if (ribbonW > 24) {
        int dy = 4 + (rand() % 6);
        int dx = -4 + static_cast<int>(sinf(phase * 1.2f) * 5.0f);
        int copyH = (h > 80) ? (h - 40) : (h / 2);
        BitBlt(hdc, dx, dy, ribbonW, copyH, hdc, 0, 0, SRCCOPY);
    }

    if ((stepCount % 220) > 150) {
        float hue = static_cast<float>(rand() % 360);
        HBRUSH hBlk = CreateSolidBrush(hsvToColorRef(hue, 1.0f, 1.0f));
        HPEN hPen = CreatePen(PS_SOLID, 2, RGB(15, 15, 15));
        HGDIOBJ oldBr = SelectObject(hdc, hBlk);
        HGDIOBJ oldPn = SelectObject(hdc, hPen);

        int bx = rand() % (w > 180 ? w - 180 : 1);
        int by = rand() % (h > 140 ? h - 140 : 1);
        int bw = 70 + (rand() % 160);
        int bh = 50 + (rand() % 120);
        Rectangle(hdc, bx, by, bx + bw, by + bh);

        SelectObject(hdc, oldPn);
        SelectObject(hdc, oldBr);
        DeleteObject(hPen);
        DeleteObject(hBlk);
    }
}

// Khuc 16: Vong dong tam + o luoi mau + soc song cheo nhe GDI
void drawConcentricMosaicAndStripesScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.14f;
    hue += 4.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int cx = (w / 2) + static_cast<int>(cosf(phase * 0.7f) * (w * 0.25f));
    int cy = (h / 2) + static_cast<int>(sinf(phase * 0.9f) * (h * 0.2f));
    for (int r = 45; r <= 240; r += 65) {
        float cHue = fmodf(hue + static_cast<float>(r) * 0.8f, 360.0f);
        HPEN hPen = CreatePen(PS_SOLID, 10, hsvToColorRef(cHue, 0.95f, 1.0f));
        HGDIOBJ oldPn = SelectObject(hdc, hPen);
        HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
        SelectObject(hdc, oldBr);
        SelectObject(hdc, oldPn);
        DeleteObject(hPen);
    }

    for (int k = 0; k < 2; ++k) {
        int gx = rand() % (w > 140 ? w - 140 : 1);
        int gy = rand() % (h > 140 ? h - 140 : 1);
        int gw = 64 + (rand() % 72);
        int gh = 64 + (rand() % 72);
        HBRUSH hBr = CreateSolidBrush(hsvToColorRef(fmodf(hue + k * 110.0f, 360.0f), 0.85f, 1.0f));
        HGDIOBJ oldBr = SelectObject(hdc, hBr);
        PatBlt(hdc, gx, gy, gw, gh, PATINVERT);
        SelectObject(hdc, oldBr);
        DeleteObject(hBr);
    }

    int bandH = 88;
    for (int y = 0; y < h; y += bandH) {
        int shiftX = static_cast<int>(sinf(phase + static_cast<float>(y) * 0.012f) * 10.0f);
        if (y + bandH <= h) {
            BitBlt(hdc, shiftX, y, w, bandH, hdc, 0, y, SRCCOPY);
        }
    }
}

// Khuc 17: Keo vet cheo/bac thang + nhieu diem mau
void drawFilamentWaveAndDiagonalTrailScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.22f;
    hue += 5.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int i = 0; i < 3; ++i) {
        int rx = rand() % (w > 220 ? w - 220 : 1);
        int ry = rand() % (h > 160 ? h - 160 : 1);
        int rw = 70 + (rand() % 130);
        int rh = 24 + (rand() % 44);
        BitBlt(hdc, rx + 12, ry + 10, rw, rh, hdc, rx, ry, SRCCOPY);
    }

    for (int p = 0; p < 32; ++p) {
        int px = rand() % w;
        int py = rand() % h;
        COLORREF pCol = hsvToColorRef(fmodf(hue + p * 17.0f, 360.0f), 0.95f, 1.0f);
        SetPixel(hdc, px, py, pCol);
    }
}

// Khuc 18: Nhieu diem mau + mang o doi sac lan dan
void drawColorNoiseAndTileShiftScene(HDC hdc, int w, int h, float& hue) {
    hue += 6.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int k = 0; k < 3; ++k) {
        int bx = rand() % (w > 160 ? w - 160 : 1);
        int by = rand() % (h > 140 ? h - 140 : 1);
        int bw = 60 + (rand() % 120);
        int bh = 45 + (rand() % 95);
        HBRUSH hBr = CreateSolidBrush(hsvToColorRef(fmodf(hue + k * 95.0f, 360.0f), 0.8f, 1.0f));
        HGDIOBJ oldBr = SelectObject(hdc, hBr);
        PatBlt(hdc, bx, by, bw, bh, PATINVERT);
        SelectObject(hdc, oldBr);
        DeleteObject(hBr);
    }

    for (int n = 0; n < 45; ++n) {
        int px = rand() % w;
        int py = rand() % h;
        COLORREF col = hsvToColorRef(fmodf(hue + n * 19.0f, 360.0f), 1.0f, 1.0f);
        SetPixel(hdc, px, py, col);
    }
}

// Khuc 19: Mang quat Pie lon + vong gon cham mau quanh man hinh
void drawPieSectorAndRainbowRippleScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.24f;
    hue += 6.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int i = 0; i < 2; ++i) {
        int rx = 110 + (rand() % (w > 260 ? w - 260 : 120));
        int ry = 90 + (rand() % (h > 220 ? h - 220 : 100));
        int rad = 110 + (rand() % 150);

        COLORREF col = ((i + static_cast<int>(phase * 3.0f)) % 3 == 0)
            ? RGB(12, 12, 12)
            : hsvToColorRef(fmodf(hue + i * 135.0f, 360.0f), 1.0f, 1.0f);

        HBRUSH hBr = CreateSolidBrush(col);
        HPEN hPn = CreatePen(PS_SOLID, 2, RGB(25, 25, 25));
        HGDIOBJ oldBr = SelectObject(hdc, hBr);
        HGDIOBJ oldPn = SelectObject(hdc, hPn);

        float a1 = phase + i * 1.4f;
        float a2 = a1 + 1.1f + (rand() % 15) * 0.1f;
        int nx1 = rx + static_cast<int>(cosf(a1) * rad);
        int ny1 = ry + static_cast<int>(sinf(a1) * rad);
        int nx2 = rx + static_cast<int>(cosf(a2) * rad);
        int ny2 = ry + static_cast<int>(sinf(a2) * rad);

        Pie(hdc, rx - rad, ry - rad, rx + rad, ry + rad, nx1, ny1, nx2, ny2);

        SelectObject(hdc, oldPn);
        SelectObject(hdc, oldBr);
        DeleteObject(hPn);
        DeleteObject(hBr);
    }

    int cx = w / 2;
    int cy = h / 2;
    int maxR = (w < h ? w : h) / 2;
    for (int ring = 1; ring <= 4; ++ring) {
        int r = ((ring * 95) + static_cast<int>(phase * 35.0f)) % (maxR > 120 ? maxR : 160);
        if (r < 30) r += 30;
        for (int s = 0; s < 14; ++s) {
            float ang = (2.0f * 3.14159265f * s) / 14.0f + phase * 0.25f;
            int px = cx + static_cast<int>(cosf(ang) * r);
            int py = cy + static_cast<int>(sinf(ang) * r);
            COLORREF pCol = hsvToColorRef(fmodf(hue + s * 26.0f + ring * 40.0f, 360.0f), 1.0f, 1.0f);
            SetPixel(hdc, px, py, pCol);
            if (px + 1 < w) SetPixel(hdc, px + 1, py, pCol);
        }
    }
}

// Khuc 20 (case 19): hieu ung tu video (bo qua chu bi loai bo)
void drawScene20VideoFinale(HDC hdc, HFONT hFont, int w, int h, float& phase, float& hue) {
    phase += 0.22f;
    hue += 5.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int rTrail = 44 + (rand() % 48);
    int tx = (w / 2) + static_cast<int>(cosf(phase * 0.9f) * (w * 0.36f));
    int ty = (h / 2) + static_cast<int>(sinf(phase * 1.15f) * (h * 0.32f));
    HBRUSH hRedBr = CreateSolidBrush(RGB(225, 15, 15));
    HPEN hDarkPen = CreatePen(PS_SOLID, 2, RGB(40, 0, 0));
    HGDIOBJ oldBr = SelectObject(hdc, hRedBr);
    HGDIOBJ oldPn = SelectObject(hdc, hDarkPen);
    Ellipse(hdc, tx - rTrail, ty - rTrail, tx + rTrail, ty + rTrail);
    SelectObject(hdc, oldPn);
    SelectObject(hdc, oldBr);
    DeleteObject(hDarkPen);
    DeleteObject(hRedBr);

    for (int i = 0; i < 2; ++i) {
        int rad = 28 + (rand() % 42);
        int cx = 60 + (rand() % (w > 140 ? w - 140 : 40));
        int cy = 60 + (rand() % (h > 140 ? h - 140 : 40));
        bool greenRing = ((i + static_cast<int>(phase * 4.0f)) % 2) == 0;
        COLORREF ringCol = greenRing ? RGB(20, 175, 45) : RGB(210, 20, 20);

        HPEN hRingPen = CreatePen(PS_SOLID, 5, ringCol);
        HGDIOBJ oldRPn = SelectObject(hdc, hRingPen);
        HGDIOBJ oldRBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - rad, cy - rad, cx + rad, cy + rad);
        SelectObject(hdc, oldRBr);
        SelectObject(hdc, oldRPn);
        DeleteObject(hRingPen);
    }

    int botH = (h > 220) ? (h / 3) : (h / 2);
    int botY = h - botH;
    if (botH > 20 && botY >= 0) {
        int shiftX = static_cast<int>(sinf(phase * 1.4f) * 14.0f);
        BitBlt(hdc, shiftX, botY, w, botH, hdc, 0, botY, SRCCOPY);
        for (int s = 0; s < 18; ++s) {
            int px = rand() % w;
            int py = botY + (rand() % botH);
            SetPixel(hdc, px, py, hsvToColorRef(fmodf(hue + s * 22.0f, 360.0f), 1.0f, 1.0f));
        }
    }

    int midW = (w > 260) ? 210 : (w / 3);
    int midH = (h > 260) ? 230 : (h / 2);
    int midX = (w - midW) / 2 + static_cast<int>(cosf(phase * 0.6f) * 45.0f);
    int midY = (h - midH) / 2;
    if (midW > 20 && midH > 20) {
        int jitterX = (rand() % 19) - 9;
        BitBlt(hdc, midX + jitterX, midY, midW, midH, hdc, midX, midY, SRCCOPY);
    }

    static const char* kFinalePhrases[] = {
        "FLLIP PCB",
        "Enjoy your new PC!!",
        "THERE IS NO MERCY!!",
        "IS THIS OHIO?!",
        "AMOGUS!!",
        "SYSTEM OVERLOADED!!",
        "WTF IS HAPPENING!!"
    };
    constexpr int kNumPhrases = sizeof(kFinalePhrases) / sizeof(kFinalePhrases[0]);

    HGDIOBJ oldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    for (int k = 0; k < 2; ++k) {
        const char* line = kFinalePhrases[rand() % kNumPhrases];
        if (containsBlockedText(line)) continue;
        SetTextColor(hdc, hsvToColorRef(fmodf(hue + k * 140.0f, 360.0f), 0.95f, 1.0f));
        int lx = 24 + (rand() % (w > 260 ? w - 260 : 20));
        int ly = 24 + (rand() % (h > 120 ? h - 120 : 20));
        safeDrawTextA(hdc, lx, ly, line);
    }
    SelectObject(hdc, oldFont);
}

// Khuc 21 (case 20): Nhieu hat tinh + keo soc ngang
void drawTriStaticNoiseScene(HDC hdc, int w, int h) {
    int bandH = 12;
    int maxShift = 22;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = (rand() % (maxShift * 2 + 1)) - maxShift;
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    for (int i = 0; i < 420; ++i) {
        int rx = rand() % (w > 1 ? w : 1);
        int ry = rand() % (h > 1 ? h : 1);
        int rw = 4 + (rand() % 28);
        int rh = 2 + (rand() % 6);
        HBRUSH br = CreateSolidBrush(RGB(rand() % 256, rand() % 256, rand() % 256));
        RECT rect = {
            rx,
            ry,
            (rx + rw < w) ? (rx + rw) : w,
            (ry + rh < h) ? (ry + rh) : h
        };
        FillRect(hdc, &rect, br);
        DeleteObject(br);
    }
}

// Khuc 22 (case 21): Vet icon X do & lech khung
void drawTriCrossTrailScene(HDC hdc, int w, int h, float& phase) {
    phase += 0.24f;
    BitBlt(hdc, (rand() % 21) - 10, (rand() % 15) - 7, w, h, hdc, 0, 0, SRCCOPY);

    for (int i = 0; i < 8; ++i) {
        int x = (w / 2) + static_cast<int>(cosf(phase * 1.5f + i * 0.65f) * (w * 0.32f));
        int y = (h / 2) + static_cast<int>(sinf(phase * 1.9f + i * 0.65f) * (h * 0.28f));
        drawRedCrossBadge(hdc, x, y, 16);
    }
}

// Khuc 23 (case 22): Luoi icon X do lap day man hinh
void drawTriCrossGridScene(HDC hdc, int w, int h, float& phase) {
    phase += 0.22f;
    int stepX = 64;
    int stepY = 64;
    int ox = static_cast<int>(sinf(phase) * 16.0f);
    int oy = static_cast<int>(cosf(phase * 1.2f) * 16.0f);

    for (int y = -stepY; y < h + stepY; y += stepY) {
        for (int x = -stepX; x < w + stepX; x += stepX) {
            drawRedCrossBadge(hdc, x + ox, y + oy, 18);
        }
    }
}

// Khuc 24 (case 23): Soc ngang da sac & vien nhieu
void drawTriColorScanlinesScene(HDC hdc, int w, int h, float& phase) {
    phase += 0.25f;
    int stripeH = 14;
    for (int y = 0; y < h; y += stripeH) {
        int sh = (y + stripeH <= h) ? stripeH : (h - y);
        int shift = static_cast<int>(sinf(phase * 2.5f + static_cast<float>(y) * 0.04f) * 24.0f);
        BitBlt(hdc, shift, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    int border = 36;
    for (int b = 0; b < 45; ++b) {
        HBRUSH br = CreateSolidBrush(RGB(rand() % 256, rand() % 256, rand() % 256));
        RECT r = { 0, 0, 0, 0 };
        int side = rand() % 4;
        if (side == 0) {
            r = { 0, rand() % (border > 1 ? border : 1), w, border };
        } else if (side == 1) {
            int topY = (h > border) ? (h - border) : 0;
            r = { 0, topY, w, h };
        } else if (side == 2) {
            r = { 0, 0, border, h };
        } else {
            int leftX = (w > border) ? (w - border) : 0;
            r = { leftX, 0, w, h };
        }
        FillRect(hdc, &r, br);
        DeleteObject(br);
    }
}

// Khuc 25 (case 24): Xoay sac cau vong & bien dang o co / vong tron
void drawTrichloroRainbowWarpScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.22f;
    hue += 6.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int stepY = 24;
    for (int y = 0; y < h; y += stepY) {
        int sh = (y + stepY <= h) ? stepY : (h - y);
        int waveX = static_cast<int>(sinf(phase * 1.5f + static_cast<float>(y) * 0.035f) * 28.0f);
        BitBlt(hdc, waveX, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    int cell = 64;
    for (int gx = 0; gx < w; gx += cell * 2) {
        for (int gy = 0; gy < h; gy += cell * 2) {
            if (((gx + gy + static_cast<int>(phase * 10.0f)) / cell) % 2 == 0) {
                HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + gx * 0.2f + gy * 0.2f, 360.0f), 0.95f, 1.0f));
                HGDIOBJ oB = SelectObject(hdc, br);
                PatBlt(hdc, gx, gy, cell, cell, PATINVERT);
                SelectObject(hdc, oB);
                DeleteObject(br);
            }
        }
    }
}

// Khuc 26 (case 25): Luoi song doc & truot khoi mau ngang
void drawTrichloroWaveGridSmearScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.24f;
    hue += 5.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int stepX = 32;
    for (int x = 0; x < w; x += stepX) {
        int sw = (x + stepX <= w) ? stepX : (w - x);
        int waveY = static_cast<int>(cosf(phase * 1.6f + static_cast<float>(x) * 0.03f) * 24.0f);
        BitBlt(hdc, x, waveY, sw, h, hdc, x, 0, SRCCOPY);
    }

    for (int i = 0; i < 4; ++i) {
        int bx = rand() % (w > 140 ? w - 140 : 1);
        int by = rand() % (h > 100 ? h - 100 : 1);
        int bw = 50 + (rand() % 90);
        int bh = 24 + (rand() % 48);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 85.0f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        HGDIOBJ oP = SelectObject(hdc, GetStockObject(NULL_PEN));
        Rectangle(hdc, bx, by, bx + bw, by + bh);
        SelectObject(hdc, oP);
        SelectObject(hdc, oB);
        DeleteObject(br);
        BitBlt(hdc, bx + ((rand() % 33) - 16), by, bw, bh, hdc, bx, by, SRCCOPY);
    }
}

// Khuc 27 (case 26): Bong tron den-trang nay & dai thanh mau zic-zac
void drawTrichloroDotsAndZigzagScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.25f;
    hue += 7.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int prevX = (w / 2) + static_cast<int>(cosf(phase * 0.85f) * (w * 0.36f));
    int prevY = (h / 2) + static_cast<int>(sinf(phase * 1.15f) * (h * 0.32f));
    for (int i = 0; i < 6; ++i) {
        int nx = (w / 2) + static_cast<int>(cosf(phase * 0.85f + i * 0.45f) * (w * 0.36f));
        int ny = (h / 2) + static_cast<int>(sinf(phase * 1.15f + i * 0.45f) * (h * 0.32f));
        HBRUSH hSegBr = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 50.0f, 360.0f), 0.95f, 1.0f));
        HPEN hSegPn = CreatePen(PS_SOLID, 2, RGB(20, 20, 20));
        HGDIOBJ oB = SelectObject(hdc, hSegBr);
        HGDIOBJ oP = SelectObject(hdc, hSegPn);
        Rectangle(hdc, nx - 28, ny - 8, nx + 28, ny + 8);
        MoveToEx(hdc, prevX, prevY, nullptr);
        LineTo(hdc, nx, ny);
        SelectObject(hdc, oP);
        SelectObject(hdc, oB);
        DeleteObject(hSegPn);
        DeleteObject(hSegBr);
        prevX = nx;
        prevY = ny;
    }

    for (int c = 0; c < 5; ++c) {
        int rad = 22 + (c * 7);
        int cx = (w / 2) + static_cast<int>(sinf(phase * 1.7f + c * 1.2f) * (w * 0.38f));
        int cy = (h / 2) + static_cast<int>(cosf(phase * 1.3f + c * 1.2f) * (h * 0.34f));
        COLORREF dotCol = ((c + static_cast<int>(phase * 3.0f)) % 2 == 0)
            ? RGB(250, 250, 250)
            : RGB(15, 15, 15);
        HBRUSH hDotBr = CreateSolidBrush(dotCol);
        HPEN hDotPn = CreatePen(PS_SOLID, 2, RGB(30, 30, 30));
        HGDIOBJ oB = SelectObject(hdc, hDotBr);
        HGDIOBJ oP = SelectObject(hdc, hDotPn);
        Ellipse(hdc, cx - rad, cy - rad, cx + rad, cy + rad);
        SelectObject(hdc, oP);
        SelectObject(hdc, oB);
        DeleteObject(hDotPn);
        DeleteObject(hDotBr);
    }
}

// Khuc 28 (case 27): Chop nen doi tong mau ruc ro
void drawTrichloroColorFlashScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.28f;
    hue += 11.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    COLORREF flashCol = hsvToColorRef(hue, 1.0f, 1.0f);
    HBRUSH hFlashBr = CreateSolidBrush(flashCol);
    HGDIOBJ oldBr = SelectObject(hdc, hFlashBr);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oldBr);
    DeleteObject(hFlashBr);

    int barH = (h > 40) ? 48 : (h / 3);
    if (barH > 6) {
        int by = rand() % (h - barH);
        BitBlt(hdc, (rand() % 33) - 16, by, w, barH, hdc, 0, by, SRCCOPY);
    }
}

// Khuc 29 (case 28): Truot khung uon song, dao sac vung va vong quet mau
void drawExtraCompatScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.21f;
    hue += 6.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = (h > 160) ? 32 : 16;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = static_cast<int>(sinf(phase * 1.3f + static_cast<float>(y) * 0.025f) * 20.0f);
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    for (int i = 0; i < 3; ++i) {
        int rx = rand() % (w > 120 ? w - 120 : 1);
        int ry = rand() % (h > 100 ? h - 100 : 1);
        int rw = 48 + (rand() % 96);
        int rh = 36 + (rand() % 72);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 90.0f, 360.0f), 0.9f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        PatBlt(hdc, rx, ry, rw, rh, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(br);
    }

    int cx = w / 2 + static_cast<int>(cosf(phase * 0.9f) * (w / 4));
    int cy = h / 2 + static_cast<int>(sinf(phase * 1.1f) * (h / 5));
    int rad = 45 + (rand() % 55);
    HPEN pn = CreatePen(PS_SOLID, 5, hsvToColorRef(fmodf(hue + 150.0f, 360.0f), 1.0f, 1.0f));
    HGDIOBJ oP = SelectObject(hdc, pn);
    HGDIOBJ oBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Ellipse(hdc, cx - rad, cy - rad, cx + rad, cy + rad);
    SelectObject(hdc, oBr);
    SelectObject(hdc, oP);
    DeleteObject(pn);
}

// Khuc 30 (case 29): Soc ngang xoay mau + khung chu nhat nhe
void drawCompatSubSceneA(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.23f;
    hue += 7.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int stripeH = 20;
    for (int y = 0; y < h; y += stripeH) {
        int sh = (y + stripeH <= h) ? stripeH : (h - y);
        int dx = static_cast<int>(cosf(phase * 1.4f + static_cast<float>(y) * 0.03f) * 18.0f);
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    for (int i = 0; i < 4; ++i) {
        int rx = rand() % (w > 100 ? w - 100 : 1);
        int ry = rand() % (h > 80 ? h - 80 : 1);
        int rw = 36 + (rand() % 64);
        int rh = 24 + (rand() % 44);
        HPEN pn = CreatePen(PS_SOLID, 3, hsvToColorRef(fmodf(hue + i * 70.0f, 360.0f), 0.95f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        HGDIOBJ oBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Rectangle(hdc, rx, ry, rx + rw, ry + rh);
        SelectObject(hdc, oBr);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }
}

// Khuc 31 (case 30): Dao sac tong man hinh + truot khoi doc
void drawCompatSubSceneB(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.19f;
    hue += 5.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    HBRUSH br = CreateSolidBrush(hsvToColorRef(hue, 0.75f, 1.0f));
    HGDIOBJ oB = SelectObject(hdc, br);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oB);
    DeleteObject(br);

    int colW = (w > 120) ? 48 : 24;
    for (int c = 0; c < 3; ++c) {
        int x = rand() % (w > colW ? w - colW : 1);
        int dy = static_cast<int>(sinf(phase + static_cast<float>(c)) * 16.0f);
        BitBlt(hdc, x, dy, colW, h, hdc, x, 0, SRCCOPY);
    }
}

// Khuc 32 (case 31): Nhoe vet icon & giat khung tung mang nho
void drawIcoIconSmearScene(HDC hdc, HICON* icons, int numIcons, int w, int h, float& phase) {
    phase += 0.24f;
    for (int i = 0; i < 4; ++i) {
        int bx = rand() % (w > 140 ? w - 140 : 1);
        int by = rand() % (h > 120 ? h - 120 : 1);
        int bw = 48 + (rand() % 96);
        int bh = 28 + (rand() % 64);
        int dx = (rand() % 29) - 14;
        int dy = (rand() % 21) - 10;
        BitBlt(hdc, bx + dx, by + dy, bw, bh, hdc, bx, by, SRCCOPY);
    }

    if (icons && numIcons > 0) {
        for (int k = 0; k < 6; ++k) {
            int ix = static_cast<int>((sinf(phase + k * 0.9f) * 0.42f + 0.5f) * (w > 48 ? w - 48 : 1));
            int iy = static_cast<int>((cosf(phase * 1.2f + k * 0.7f) * 0.42f + 0.5f) * (h > 48 ? h - 48 : 1));
            DrawIcon(hdc, ix, iy, icons[rand() % numIcons]);
        }
    }
}

// Khuc 33 (case 32): Xoay lech goc nhe & nhap nhay dom mau
void drawIcoTiltAndSpeckleScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.02f;
    hue += 6.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    float cosA = cosf(phase), sinA = sinf(phase);
    float scale = 0.988f;
    float cx = static_cast<float>(w) * 0.5f;
    float cy = static_cast<float>(h) * 0.5f;

    POINT dstPts[3];
    dstPts[0].x = static_cast<LONG>(cx + ((-cx) * scale) * cosA - ((-cy) * scale) * sinA);
    dstPts[0].y = static_cast<LONG>(cy + ((-cx) * scale) * sinA + ((-cy) * scale) * cosA);
    dstPts[1].x = static_cast<LONG>(cx + ((cx) * scale) * cosA - ((-cy) * scale) * sinA);
    dstPts[1].y = static_cast<LONG>(cy + ((cx) * scale) * sinA + ((-cy) * scale) * cosA);
    dstPts[2].x = static_cast<LONG>(cx + ((-cx) * scale) * cosA - ((cy) * scale) * sinA);
    dstPts[2].y = static_cast<LONG>(cy + ((-cx) * scale) * sinA + ((cy) * scale) * cosA);
    PlgBlt(hdc, dstPts, hdc, 0, 0, w, h, nullptr, 0, 0);

    for (int i = 0; i < 36; ++i) {
        int px = rand() % w;
        int py = rand() % h;
        SetPixel(hdc, px, py, hsvToColorRef(fmodf(hue + i * 15.0f, 360.0f), 1.0f, 1.0f));
    }
}

// Khuc 34 (case 33): Quet dai mau cau vong ngang & nhan ban icon rai rac
void drawIcoRainbowBandAndIconsScene(HDC hdc, HICON* icons, int numIcons, int w, int h, float& phase, float& hue) {
    phase += 0.22f;
    hue += 7.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = (h > 120) ? 28 : 14;
    int startY = static_cast<int>((sinf(phase) * 0.5f + 0.5f) * (h > bandH ? h - bandH : 0));
    HBRUSH br = CreateSolidBrush(hsvToColorRef(hue, 0.9f, 1.0f));
    HGDIOBJ oB = SelectObject(hdc, br);
    PatBlt(hdc, 0, startY, w, bandH, PATINVERT);
    SelectObject(hdc, oB);
    DeleteObject(br);

    if (icons && numIcons > 0) {
        for (int i = 0; i < 5; ++i) {
            DrawIcon(hdc, rand() % (w > 36 ? w - 36 : 1), rand() % (h > 36 ? h - 36 : 1), icons[rand() % numIcons]);
        }
    }
}

// Khuc 35 (case 34): Dao sac tung dai doc & keo le mep man hinh
void drawIcoVerticalSliceInvertScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.25f;
    hue += 8.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int colW = (w > 180) ? 64 : 32;
    for (int i = 0; i < 3; ++i) {
        int x = rand() % (w > colW ? w - colW : 1);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 95.0f, 360.0f), 0.95f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        PatBlt(hdc, x, 0, colW, h, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(br);
    }

    int edgeW = (w > 120) ? 56 : 24;
    int dy = static_cast<int>(cosf(phase * 1.5f) * 14.0f);
    BitBlt(hdc, 0, dy, edgeW, h, hdc, 0, 0, SRCCOPY);
    BitBlt(hdc, w - edgeW, -dy, edgeW, h, hdc, w - edgeW, 0, SRCCOPY);
}

// Khuc 36 (case 35): Nhap nhay vong tron doi xung & nhieu diem sang toi
void drawIcoSymmetryRingsScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.26f;
    hue += 9.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int cx = w / 2;
    int cy = h / 2;
    int maxR = ((w < h ? w : h) / 2) - 20;
    if (maxR < 50) maxR = 50;

    for (int r = 30; r <= maxR; r += 48) {
        HPEN pn = CreatePen(PS_SOLID, 4, hsvToColorRef(fmodf(hue + r * 1.2f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        HGDIOBJ oBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
        SelectObject(hdc, oBr);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }

    for (int i = 0; i < 40; ++i) {
        COLORREF c = ((i + static_cast<int>(phase * 4.0f)) % 2 == 0) ? RGB(255, 255, 255) : RGB(15, 15, 15);
        SetPixel(hdc, rand() % w, rand() % h, c);
    }
}

// Khuc 37 (case 36): Cao trao cuoi - giat dai ngang nhanh, doi sac ruc & rai icon
void drawIcoFinaleChaosScene(HDC hdc, HICON* icons, int numIcons, int w, int h, float& phase, float& hue) {
    phase += 0.30f;
    hue += 12.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = 18;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = (rand() % 33) - 16;
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    HBRUSH br = CreateSolidBrush(hsvToColorRef(hue, 1.0f, 1.0f));
    HGDIOBJ oB = SelectObject(hdc, br);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oB);
    DeleteObject(br);

    if (icons && numIcons > 0) {
        for (int i = 0; i < 8; ++i) {
            DrawIcon(hdc, rand() % (w > 36 ? w - 36 : 1), rand() % (h > 36 ? h - 36 : 1), icons[rand() % numIcons]);
        }
    }
}

// Khuc 38 (case 37): Lat dao tung mang vuong & giat dai ngang nhe
void drawBtfTileInvertAndBandScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.21f;
    hue += 6.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int i = 0; i < 4; ++i) {
        int rx = rand() % (w > 140 ? w - 140 : 1);
        int ry = rand() % (h > 120 ? h - 120 : 1);
        int rw = 52 + (rand() % 84);
        int rh = 44 + (rand() % 72);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 80.0f, 360.0f), 0.9f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        PatBlt(hdc, rx, ry, rw, rh, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(br);
    }

    int by = static_cast<int>((sinf(phase) * 0.5f + 0.5f) * (h > 48 ? h - 48 : 0));
    BitBlt(hdc, (rand() % 25) - 12, by, w, 36, hdc, 0, by, SRCCOPY);
}

// Khuc 39 (case 38): Nhan chu noi an toan & nhap nhay vach ngang doi xung
void drawBtfFloatingCaptionsAndBarsScene(HDC hdc, HFONT hFont, int w, int h, float& phase, float& hue) {
    static const char* kScene39Labels[] = {
        "SIGNAL UNSTABLE",
        "FRAME DRIFT",
        "DISPLAY PULSE",
        "CORE LOOP",
        "NO EXIT HERE"
    };
    constexpr int kCount = sizeof(kScene39Labels) / sizeof(kScene39Labels[0]);

    phase += 0.23f;
    hue += 7.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int barH = 22;
    int topY = h / 4 + static_cast<int>(sinf(phase) * 24.0f);
    int botY = (h * 3) / 4 - static_cast<int>(sinf(phase) * 24.0f);
    if (topY >= 0 && topY + barH <= h) {
        BitBlt(hdc, 10, topY, w - 10, barH, hdc, 0, topY, SRCCOPY);
    }
    if (botY >= 0 && botY + barH <= h) {
        BitBlt(hdc, -10, botY, w, barH, hdc, 0, botY, SRCCOPY);
    }

    HGDIOBJ oldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    const char* txt = kScene39Labels[rand() % kCount];
    if (!containsBlockedText(txt)) {
        SetTextColor(hdc, hsvToColorRef(hue, 0.95f, 1.0f));
        int tx = 30 + (rand() % (w > 260 ? w - 260 : 20));
        int ty = 30 + (rand() % (h > 100 ? h - 100 : 20));
        safeDrawTextA(hdc, tx, ty, txt);
    }
    SelectObject(hdc, oldFont);
}

// Khuc 40 (case 39): Keo dan bien dang tung dai ngang & nhap nhay diem mau
void drawBtfHorizontalStretchScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.25f;
    hue += 8.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int i = 0; i < 3; ++i) {
        int sy = rand() % (h > 60 ? h - 60 : 1);
        int sh = 18 + (rand() % 30);
        int srcW = (w > 180) ? (120 + (rand() % 120)) : (w / 2);
        int dstW = srcW + ((rand() % 61) - 30);
        if (srcW > 20 && dstW > 20) {
            StretchBlt(hdc, 0, sy, dstW, sh, hdc, 0, sy, srcW, sh, SRCCOPY);
        }
    }

    for (int p = 0; p < 34; ++p) {
        SetPixel(hdc, rand() % w, rand() % h, hsvToColorRef(fmodf(hue + p * 14.0f, 360.0f), 1.0f, 1.0f));
    }
}

// Khuc 41 (case 40): Vong tron doi mau long nhau & nhoe khung sang hai ben
void drawBtfNestedRingsSmearScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.22f;
    hue += 7.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int cx = w / 2 + static_cast<int>(cosf(phase * 0.8f) * (w / 6));
    int cy = h / 2 + static_cast<int>(sinf(phase * 1.1f) * (h / 6));

    for (int r = 24; r <= 180; r += 38) {
        HPEN pn = CreatePen(PS_SOLID, 4, hsvToColorRef(fmodf(hue + r * 1.5f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        HGDIOBJ oBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - r, cy - r, cx + r, cy + r);
        SelectObject(hdc, oBr);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }

    int sideW = (w > 160) ? 72 : 28;
    BitBlt(hdc, -6, 0, sideW, h, hdc, 0, 0, SRCCOPY);
    BitBlt(hdc, w - sideW + 6, 0, sideW, h, hdc, w - sideW, 0, SRCCOPY);
}

// Khuc 42 (case 41): Giat rung khung giua man hinh & quet dai sac cau vong
void drawBtfCenterJitterRainbowScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.27f;
    hue += 9.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int boxW = (w > 320) ? 260 : (w / 2);
    int boxH = (h > 260) ? 200 : (h / 2);
    int bx = (w - boxW) / 2;
    int by = (h - boxH) / 2;
    int jx = (rand() % 29) - 14;
    int jy = (rand() % 23) - 11;
    BitBlt(hdc, bx + jx, by + jy, boxW, boxH, hdc, bx, by, SRCCOPY);

    int sweepY = static_cast<int>((cosf(phase) * 0.5f + 0.5f) * (h > 30 ? h - 30 : 0));
    HBRUSH br = CreateSolidBrush(hsvToColorRef(hue, 0.9f, 1.0f));
    HGDIOBJ oB = SelectObject(hdc, br);
    PatBlt(hdc, 0, sweepY, w, 24, PATINVERT);
    SelectObject(hdc, oB);
    DeleteObject(br);
}

// Khuc 43 (case 42): Luoi soc ngang/doc doi mau & nhap nhay diem sang toi
void drawBtfCrossGridFlashScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.24f;
    hue += 8.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int step = 72;
    int ox = static_cast<int>(sinf(phase) * 14.0f);
    int oy = static_cast<int>(cosf(phase * 1.3f) * 14.0f);

    for (int x = 0; x < w; x += step) {
        int colW = 14;
        if (x + ox >= 0 && x + ox + colW <= w) {
            BitBlt(hdc, x + ox, 0, colW, h, hdc, x, 0, SRCCOPY);
        }
    }
    for (int y = 0; y < h; y += step) {
        int rowH = 14;
        if (y + oy >= 0 && y + oy + rowH <= h) {
            BitBlt(hdc, 0, y + oy, w, rowH, hdc, 0, y, SRCCOPY);
        }
    }

    for (int i = 0; i < 38; ++i) {
        COLORREF col = ((i + static_cast<int>(phase * 3.0f)) % 2 == 0)
            ? hsvToColorRef(fmodf(hue + i * 19.0f, 360.0f), 1.0f, 1.0f)
            : RGB(20, 20, 20);
        SetPixel(hdc, rand() % w, rand() % h, col);
    }
}

// Khuc 44 (case 43): Cao trao cuoi - dao sac nhanh, giat dai khung & rai icon
void drawBtfFinalOverdriveScene(HDC hdc, HICON* icons, int numIcons, int w, int h, float& phase, float& hue) {
    phase += 0.32f;
    hue += 13.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = 20;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = (rand() % 37) - 18;
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    HBRUSH br = CreateSolidBrush(hsvToColorRef(hue, 1.0f, 1.0f));
    HGDIOBJ oB = SelectObject(hdc, br);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oB);
    DeleteObject(br);

    if (icons && numIcons > 0) {
        for (int i = 0; i < 8; ++i) {
            DrawIcon(hdc, rand() % (w > 36 ? w - 36 : 1), rand() % (h > 36 ? h - 36 : 1), icons[rand() % numIcons]);
        }
    }
}

// Khuc 45 (case 44): Tia hoi tu xoay + quet doi sac cau vong & nhan chu da loc
void drawHe0450StyleScene(HDC hdc, HFONT hFont, int w, int h, float& phase, float& hue) {
    static const char* kHe0450SafeLabels[] = {
        "SIGNAL OVERFLOW",
        "BYTEBEAT PULSE",
        "CORE DISTORTION",
        "NO ESCAPE",
        "SYSTEM OVERDRIVE"
    };
    constexpr int kLabelCount = sizeof(kHe0450SafeLabels) / sizeof(kHe0450SafeLabels[0]);

    phase += 0.28f;
    hue += 10.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = (h > 140) ? 26 : 14;
    int sweepY = static_cast<int>((sinf(phase * 0.9f) * 0.5f + 0.5f) * (h > bandH ? h - bandH : 0));
    HBRUSH hSweepBr = CreateSolidBrush(hsvToColorRef(hue, 0.95f, 1.0f));
    HGDIOBJ oldBr = SelectObject(hdc, hSweepBr);
    PatBlt(hdc, 0, sweepY, w, bandH, PATINVERT);
    SelectObject(hdc, oldBr);
    DeleteObject(hSweepBr);

    int cx = w / 2 + static_cast<int>(cosf(phase * 0.6f) * (w * 0.14f));
    int cy = h / 2 + static_cast<int>(sinf(phase * 0.8f) * (h * 0.14f));
    int radius = ((w > h) ? w : h) / 2;

    for (int i = 0; i < 8; ++i) {
        float ang = phase * 0.55f + (2.0f * 3.14159265f * i) / 8.0f;
        int ex = cx + static_cast<int>(cosf(ang) * radius);
        int ey = cy + static_cast<int>(sinf(ang) * radius);
        HPEN hRayPen = CreatePen(PS_SOLID, 4, hsvToColorRef(fmodf(hue + i * 42.0f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oldPn = SelectObject(hdc, hRayPen);
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, ex, ey);
        SelectObject(hdc, oldPn);
        DeleteObject(hRayPen);
    }

    int boxW = (w > 280) ? 220 : (w / 2);
    int boxH = (h > 220) ? 160 : (h / 2);
    int bx = (w - boxW) / 2;
    int by = (h - boxH) / 2;
    BitBlt(hdc, bx + ((rand() % 21) - 10), by + ((rand() % 17) - 8), boxW, boxH, hdc, bx, by, SRCCOPY);

    HGDIOBJ oldFont = SelectObject(hdc, hFont);
    SetBkMode(hdc, TRANSPARENT);
    const char* txt = kHe0450SafeLabels[rand() % kLabelCount];
    if (!containsBlockedText(txt)) {
        SetTextColor(hdc, hsvToColorRef(fmodf(hue + 160.0f, 360.0f), 0.95f, 1.0f));
        int tx = 28 + (rand() % (w > 260 ? w - 260 : 20));
        int ty = 28 + (rand() % (h > 100 ? h - 100 : 20));
        safeDrawTextA(hdc, tx, ty, txt);
    }
    SelectObject(hdc, oldFont);
}

// Khuc 46 (case 45): Doi mau nen ruc ro + cac khoi cua so nhap nhay
void drawVidSegment0015ColorBlocksScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.24f;
    hue += 8.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    HBRUSH hBg = CreateSolidBrush(hsvToColorRef(hue, 0.78f, 1.0f));
    HGDIOBJ oBr = SelectObject(hdc, hBg);
    PatBlt(hdc, 0, 0, w, h, PATINVERT);
    SelectObject(hdc, oBr);
    DeleteObject(hBg);

    for (int i = 0; i < 3; ++i) {
        int bx = 60 + (rand() % (w > 220 ? w - 220 : 40));
        int by = 60 + (rand() % (h > 180 ? h - 180 : 40));
        int bw = 90 + (rand() % 170);
        int bh = 70 + (rand() % 150);
        HBRUSH hBox = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 115.0f, 360.0f), 0.95f, 1.0f));
        HPEN hPen = CreatePen(PS_SOLID, 3, RGB(20, 20, 20));
        HGDIOBJ oB = SelectObject(hdc, hBox);
        HGDIOBJ oP = SelectObject(hdc, hPen);
        Rectangle(hdc, bx, by, bx + bw, by + bh);
        SelectObject(hdc, oP);
        SelectObject(hdc, oB);
        DeleteObject(hPen);
        DeleteObject(hBox);
    }

    int sliceY = rand() % (h > 40 ? h - 40 : 1);
    BitBlt(hdc, (rand() % 29) - 14, sliceY, w, 28, hdc, 0, sliceY, SRCCOPY);
}

// Khuc 47 (case 46): Keo dai mau doc/ngang + giat khung va nhieu soc
void drawVidSegment0046SmearFreezeScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.26f;
    hue += 9.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int colX = (w / 2) - 90 + static_cast<int>(sinf(phase * 0.8f) * 60.0f);
    if (colX < 0) colX = 0;
    int colW = (w > 220) ? 180 : (w / 3);
    if (colW > 20) {
        BitBlt(hdc, colX + ((rand() % 17) - 8), 0, colW, h, hdc, colX, 0, SRCCOPY);
    }

    int leftW = (w > 240) ? 210 : (w / 3);
    if (leftW > 20) {
        BitBlt(hdc, -6, (rand() % 13) - 6, leftW, h, hdc, 0, 0, SRCCOPY);
    }

    for (int i = 0; i < 3; ++i) {
        int sy = rand() % (h > 36 ? h - 36 : 1);
        BitBlt(hdc, (rand() % 33) - 16, sy, w, 18, hdc, 0, sy, SRCCOPY);
    }
}

// Khuc 48 (case 47): Nao man hinh sang trang + tia xien va vach xanh nhe
void drawVidSegment0118WhiteFlashRaysScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.28f;
    hue += 10.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    if ((rand() % 4) == 0) {
        HBRUSH hWhite = CreateSolidBrush(RGB(252, 252, 252));
        RECT rc = { 0, 0, w, h };
        FillRect(hdc, &rc, hWhite);
        DeleteObject(hWhite);
    }

    int cx = w / 2;
    int cy = h / 2;
    for (int i = 0; i < 6; ++i) {
        float ang = phase * 0.45f + (2.0f * 3.14159265f * i) / 6.0f;
        int ex = cx + static_cast<int>(cosf(ang) * (w > h ? w : h));
        int ey = cy + static_cast<int>(sinf(ang) * (w > h ? w : h));
        HPEN hPen = CreatePen(PS_SOLID, 3, hsvToColorRef(fmodf(hue + i * 55.0f, 360.0f), 0.9f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, hPen);
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, ex, ey);
        SelectObject(hdc, oP);
        DeleteObject(hPen);
    }

    int barY = h / 2 + static_cast<int>(sinf(phase * 1.6f) * 45.0f);
    if (barY > 10 && barY + 14 < h) {
        HBRUSH hBar = CreateSolidBrush(RGB(25, 95, 225));
        RECT br = { (w / 2) - 110, barY, (w / 2) + 110, barY + 12 };
        FillRect(hdc, &br, hBar);
        DeleteObject(hBar);
    }
}

// Khuc 49 (case 48): Mang xoay luon song quanh vung sang & dai mau goc duoi phai
void drawVidSegment0149SwirlCornerScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.25f;
    hue += 8.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int step = 64;
    for (int y = 0; y < h; y += step) {
        for (int x = 0; x < w; x += step) {
            bool nearCenter = (abs(x - w / 2) < w / 4) && (abs(y - h / 2) < h / 4);
            if (!nearCenter && ((x + y + static_cast<int>(phase * 12.0f)) / step) % 2 == 0) {
                int dx = static_cast<int>(sinf(phase + x * 0.02f) * 14.0f);
                int dy = static_cast<int>(cosf(phase + y * 0.02f) * 14.0f);
                BitBlt(hdc, x + dx, y + dy, step, step, hdc, x, y, SRCCOPY);
            }
        }
    }

    int cw = (w > 220) ? 180 : (w / 3);
    int ch = (h > 220) ? 160 : (h / 3);
    if (cw > 24 && ch > 24) {
        int sx = static_cast<int>((cosf(phase * 1.4f) * 0.5f + 0.5f) * (w - cw));
        int sy = static_cast<int>((sinf(phase * 1.7f) * 0.5f + 0.5f) * (h - ch));
        HBRUSH hC = CreateSolidBrush(hsvToColorRef(hue, 1.0f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, hC);
        PatBlt(hdc, sx, sy, cw, ch, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(hC);
    }
}

// Khuc 50 (case 49): Bien dang vong tron/caro & nhieu mau cao trao
void drawVidSegment0221HighNoiseClimaxScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.32f;
    hue += 12.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int cx = w / 2;
    int cy = h / 2;
    int maxR = ((w < h ? w : h) / 2) - 16;
    if (maxR < 40) maxR = 40;

    for (int r = 24; r <= maxR; r += 36) {
        HPEN pn = CreatePen(PS_SOLID, 4, hsvToColorRef(fmodf(hue + r * 1.8f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        HGDIOBJ oBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        Ellipse(hdc, cx - r + static_cast<int>(sinf(phase + r) * 10.0f), cy - r, cx + r, cy + r);
        SelectObject(hdc, oBr);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }

    for (int i = 0; i < 280; ++i) {
        int rx = rand() % (w > 1 ? w : 1);
        int ry = rand() % (h > 1 ? h : 1);
        int rw = 6 + (rand() % 24);
        int rh = 4 + (rand() % 14);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 11.0f, 360.0f), 1.0f, 1.0f));
        RECT rect = {
            rx,
            ry,
            (rx + rw < w) ? (rx + rw) : w,
            (ry + rh < h) ? (ry + rh) : h
        };
        FillRect(hdc, &rect, br);
        DeleteObject(br);
    }
}

// Khuc 51 (case 50): Bien dang luon song / xoan mang mau ruc ro (bo chu bi loai bo)
void drawNzSegment0024SwirlWarpScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.25f;
    hue += 9.5f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = (h > 180) ? 36 : 18;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = static_cast<int>(sinf(phase * 1.4f + static_cast<float>(y) * 0.025f) * 26.0f);
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    for (int i = 0; i < 3; ++i) {
        int rx = rand() % (w > 140 ? w - 140 : 1);
        int ry = rand() % (h > 120 ? h - 120 : 1);
        int rw = 64 + (rand() % 110);
        int rh = 48 + (rand() % 90);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 105.0f, 360.0f), 0.95f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        PatBlt(hdc, rx, ry, rw, rh, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(br);
    }
}

// Khuc 52 (case 51): Nhieu hat soc ngang day dac & doi sac tang dan (bo chu bi loai bo)
void drawNzSegment0103ScanNoiseScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.29f;
    hue += 11.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int bandH = 14;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        int dx = (rand() % 35) - 17;
        BitBlt(hdc, dx, y, w, sh, hdc, 0, y, SRCCOPY);
    }

    for (int i = 0; i < 320; ++i) {
        int rx = rand() % (w > 1 ? w : 1);
        int ry = rand() % (h > 1 ? h : 1);
        int rw = 5 + (rand() % 24);
        int rh = 2 + (rand() % 8);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 13.0f, 360.0f), 1.0f, 1.0f));
        RECT rect = {
            rx,
            ry,
            (rx + rw < w) ? (rx + rw) : w,
            (ry + rh < h) ? (ry + rh) : h
        };
        FillRect(hdc, &rect, br);
        DeleteObject(br);
    }
}

// Khuc 53 (case 52): Luoi cheo / nhieu hat dam & vet net dut chuyen dong (bo chu bi loai bo)
void drawNzSegment0203DiagonalGridNoiseScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.27f;
    hue += 10.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int step = 76;
    int shiftX = static_cast<int>(sinf(phase * 1.2f) * 24.0f);
    for (int x = -step; x < w + step; x += step) {
        HPEN pn = CreatePen(PS_SOLID, 3, hsvToColorRef(fmodf(hue + x * 0.4f, 360.0f), 0.95f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        MoveToEx(hdc, x + shiftX, 0, nullptr);
        LineTo(hdc, x + shiftX + (h / 2), h);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }

    for (int i = 0; i < 240; ++i) {
        int px = rand() % w;
        int py = rand() % h;
        SetPixel(hdc, px, py, hsvToColorRef(fmodf(hue + i * 17.0f, 360.0f), 1.0f, 1.0f));
    }
}

// Khuc 54 (case 53): Luoi o vuong da sac & dai mau quanh vung trung tam (bo chu bi loai bo)
void drawNzSegment0234MosaicCenterScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.26f;
    hue += 9.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int cell = 68;
    for (int y = 0; y < h; y += cell) {
        for (int x = 0; x < w; x += cell) {
            if (((x + y + static_cast<int>(phase * 10.0f)) / cell) % 2 == 0) {
                HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + x * 0.25f + y * 0.25f, 360.0f), 0.95f, 1.0f));
                HGDIOBJ oB = SelectObject(hdc, br);
                PatBlt(hdc, x, y, cell, cell, PATINVERT);
                SelectObject(hdc, oB);
                DeleteObject(br);
            }
        }
    }

    int cx = w / 2 + static_cast<int>(cosf(phase) * (w / 6));
    int cy = h / 2 + static_cast<int>(sinf(phase * 1.2f) * (h / 6));
    BitBlt(hdc, cx - 90 + ((rand() % 19) - 9), cy - 70, 180, 140, hdc, cx - 90, cy - 70, SRCCOPY);
}

// Khuc 55 (case 54): Nhap nhay nhieu hat day dac & vet net doi mau (bo chu bi loai bo)
void drawNzSegment0304HeavySpeckleStreaksScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.31f;
    hue += 12.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    for (int i = 0; i < 360; ++i) {
        int rx = rand() % (w > 1 ? w : 1);
        int ry = rand() % (h > 1 ? h : 1);
        int rw = 4 + (rand() % 18);
        int rh = 3 + (rand() % 12);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + i * 9.0f, 360.0f), 1.0f, 1.0f));
        RECT rect = {
            rx,
            ry,
            (rx + rw < w) ? (rx + rw) : w,
            (ry + rh < h) ? (ry + rh) : h
        };
        FillRect(hdc, &rect, br);
        DeleteObject(br);
    }

    for (int s = 0; s < 5; ++s) {
        int x1 = rand() % w;
        int y1 = rand() % h;
        int x2 = x1 + ((rand() % 241) - 120);
        int y2 = y1 + ((rand() % 241) - 120);
        HPEN pn = CreatePen(PS_SOLID, 4, hsvToColorRef(fmodf(hue + s * 65.0f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oP = SelectObject(hdc, pn);
        MoveToEx(hdc, x1, y1, nullptr);
        LineTo(hdc, x2, y2);
        SelectObject(hdc, oP);
        DeleteObject(pn);
    }
}

// Khuc 56 (case 55): Dai sac cau vong dam & nhap nhay vet net cao trao (bo chu bi loai bo)
void drawNzSegment0434RainbowClimaxScene(HDC hdc, int w, int h, float& phase, float& hue) {
    phase += 0.34f;
    hue += 14.0f;
    if (hue >= 360.0f) hue -= 360.0f;

    int barH = (h > 120) ? 32 : 16;
    for (int y = 0; y < h; y += barH) {
        int sh = (y + barH <= h) ? barH : (h - y);
        HBRUSH br = CreateSolidBrush(hsvToColorRef(fmodf(hue + y * 0.35f, 360.0f), 1.0f, 1.0f));
        HGDIOBJ oB = SelectObject(hdc, br);
        PatBlt(hdc, 0, y, w, sh, PATINVERT);
        SelectObject(hdc, oB);
        DeleteObject(br);
    }

    int bandH = 18;
    for (int y = 0; y < h; y += bandH) {
        int sh = (y + bandH <= h) ? bandH : (h - y);
        BitBlt(hdc, (rand() % 33) - 16, y, w, sh, hdc, 0, y, SRCCOPY);
    }
}

// Hieu ung ap dung cho TAT CA CAC KHUC: gon song ngang nhe + giat chuot +-28px & nhan ban 55 con tro chuot
void drawGlobalWaveAndCursorEffect(HDC hdc, HCURSOR hCursor, int w, int h, float& globalWavePhase, int& frameTick) {
    globalWavePhase += 0.16f;
    ++frameTick;

    if ((frameTick % 2) == 0 && h > 110) {
        int bandH = 96;
        int bandY = static_cast<int>((sinf(globalWavePhase * 0.5f) * 0.5f + 0.5f) * (h - bandH));
        int shiftX = static_cast<int>(sinf(globalWavePhase) * 7.0f);
        BitBlt(hdc, shiftX, bandY, w, bandH, hdc, 0, bandY, SRCCOPY);
    }

    POINT cur = {};
    if (GetCursorPos(&cur)) {
        int jx = (rand() % 57) - 28; // Giat -28 .. +28 px moi nhip
        int jy = (rand() % 57) - 28;
        int nx = cur.x + jx;
        int ny = cur.y + jy;

        if (nx < 2) nx = 2;
        if (nx > w - 3) nx = w - 3;
        if (ny < 2) ny = 2;
        if (ny > h - 3) ny = h - 3;

        SetCursorPos(nx, ny);
    }

    if (hCursor) {
        for (int i = 0; i < 55; ++i) { // Nhan ban 55 con tro moi nhip
            int cx = rand() % (w > 32 ? w - 32 : 1);
            int cy = rand() % (h > 32 ? h - 32 : 1);
            DrawIcon(hdc, cx, cy, reinterpret_cast<HICON>(hCursor));
        }
    }
}

// Doi cong thuc Bytebeat theo tung phan doan 30 giay (56 khuc)
inline BYTE bytebeatByScene(unsigned int t, int scene) {
    switch (scene % NUM_EFFECTS) {
        case 0:
            return static_cast<BYTE>((t * ((t >> 10 | t >> 8) & 63 & t >> 4)) & 0xFF);
        case 1:
            return static_cast<BYTE>(((t * (t >> 8 | t >> 9) & 46 & t >> 8)) ^ (t & t >> 13 | t >> 6));
        case 2:
            return static_cast<BYTE>(((t >> 6 | t | t >> (t >> 16)) * 10 + ((t >> 11) & 7)) & 0xFF);
        case 3:
            return static_cast<BYTE>((t * ((t >> 5 | t >> 8)) | (t >> 7)) & 0xFF);
        case 4:
            return static_cast<BYTE>(((t * (t >> 7 | t >> 9) & 55) + (t >> 4 & 15)) & 0xFF);
        case 5:
            return static_cast<BYTE>(((t * (t >> 9 | t >> 13)) & 15) * 16 ^ (t >> 4));
        case 6:
            return static_cast<BYTE>(((t * (t >> 6 | t >> 11)) & 31) * 8 ^ (t >> 3));
        case 7:
            return static_cast<BYTE>(((t >> 5) * ((t >> 9) & 7) + (t >> 2)) & 0xFF);
        case 8:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 12) & 23)) ^ (t >> 5)) & 0xFF);
        case 9:
            return static_cast<BYTE>(((t >> 4) * ((t >> 8 | t >> 11) & 15) + (t >> 3)) & 0xFF);
        case 10:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 10) & 29)) ^ ((t >> 7) & 31)) & 0xFF);
        case 11:
            return static_cast<BYTE>((((t >> 5) | (t >> 9)) * ((t >> 3) & 15)) & 0xFF);
        case 12:
            return static_cast<BYTE>(((t * ((t >> 8 | t >> 12) & 19)) + ((t >> 6) & 15)) & 0xFF);
        case 13:
            return static_cast<BYTE>((((t >> 4) ^ (t >> 8)) * ((t >> 10) & 7) + (t >> 2)) & 0xFF);
        case 14:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 13) & 37)) ^ ((t >> 4) & 15)) & 0xFF);
        case 15:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 12) & 43)) ^ ((t >> 3) & 31)) & 0xFF);
        case 16:
            return static_cast<BYTE>(((t * ((t >> 5 | t >> 11) & 47)) ^ (t >> 6)) & 0xFF);
        case 17:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 10) & 53)) ^ ((t >> 5) & 15)) & 0xFF);
        case 18:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 11) & 59)) ^ ((t >> 4) & 23)) & 0xFF);
        case 19:
            return static_cast<BYTE>(((t * ((t >> 5 | t >> 12) & 61)) ^ ((t >> 3) & 31)) & 0xFF);
        case 20:
            return static_cast<BYTE>((((t * ((t >> 7 | t >> 11) & 31)) + (t >> 3)) ^ (t >> 6)) & 0xFF);
        case 21:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 10) & 27)) ^ ((t >> 4) * 9)) & 0xFF);
        case 22:
            return static_cast<BYTE>((((t * ((t >> 5 | t >> 9) & 43)) | (t >> 8)) ^ (t >> 2)) & 0xFF);
        case 23:
            return static_cast<BYTE>((((t >> 4 | t * 3) & 127) ^ (t >> 9 & 31)) & 0xFF);
        case 24:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 11) & 31)) ^ ((t >> 3) * 7)) & 0xFF);
        case 25:
            return static_cast<BYTE>((((t >> 5) * ((t >> 8 | t >> 12) & 23)) ^ (t >> 4)) & 0xFF);
        case 26:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 10) & 39)) + ((t >> 5) & 15)) & 0xFF);
        case 27:
            return static_cast<BYTE>((((t >> 3 | t * 5) & 127) ^ ((t >> 7) & 31)) & 0xFF);
        case 28:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 10) & 35)) ^ ((t >> 4) * 5)) & 0xFF);
        case 29:
            return static_cast<BYTE>((((t >> 4) * ((t >> 7 | t >> 11) & 21)) + ((t >> 3) & 15)) & 0xFF);
        case 30:
            return static_cast<BYTE>((((t >> 5 | t * 7) & 127) ^ ((t >> 6) & 31)) & 0xFF);
        case 31:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 9) & 29)) ^ ((t >> 5) * 3)) & 0xFF);
        case 32:
            return static_cast<BYTE>((((t >> 4) * ((t >> 8 | t >> 12) & 17)) ^ (t >> 7)) & 0xFF);
        case 33:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 11) & 33)) + ((t >> 4) & 31)) & 0xFF);
        case 34:
            return static_cast<BYTE>((((t >> 3 | t * 6) & 127) ^ ((t >> 8) & 23)) & 0xFF);
        case 35:
            return static_cast<BYTE>(((t * ((t >> 5 | t >> 10) & 41)) ^ ((t >> 3) & 15)) & 0xFF);
        case 36:
            return static_cast<BYTE>((((t >> 4 | t * 9) & 127) ^ ((t >> 5) * 3)) & 0xFF);
        case 37:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 11) & 25)) ^ ((t >> 4) * 7)) & 0xFF);
        case 38:
            return static_cast<BYTE>((((t >> 5) * ((t >> 7 | t >> 10) & 19)) + ((t >> 2) & 15)) & 0xFF);
        case 39:
            return static_cast<BYTE>(((t * ((t >> 8 | t >> 12) & 31)) ^ ((t >> 6) & 23)) & 0xFF);
        case 40:
            return static_cast<BYTE>((((t >> 3 | t * 4) & 127) ^ ((t >> 7) * 3)) & 0xFF);
        case 41:
            return static_cast<BYTE>(((t * ((t >> 5 | t >> 9) & 45)) + ((t >> 3) & 19)) & 0xFF);
        case 42:
            return static_cast<BYTE>((((t >> 4) * ((t >> 8 | t >> 11) & 27)) ^ (t >> 5)) & 0xFF);
        case 43:
            return static_cast<BYTE>((((t >> 3 | t * 11) & 127) ^ ((t >> 6) * 5)) & 0xFF);
        case 44:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 12) & 45)) ^ ((t >> 4) * 9)) & 0xFF);
        case 45:
            return static_cast<BYTE>((((t >> 3 | t * 2) & 127) ^ ((t >> 7) & 15)) & 0xFF);
        case 46:
            return static_cast<BYTE>(((t * ((t >> 8 | t >> 11) & 37)) + ((t >> 5) * 3)) & 0xFF);
        case 47:
            return static_cast<BYTE>((((t >> 4 | t * 13) & 127) ^ ((t >> 6) & 29)) & 0xFF);
        case 48:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 12) & 49)) ^ ((t >> 3) * 11)) & 0xFF);
        case 49:
            return static_cast<BYTE>((((t >> 2 | t * 15) & 127) ^ ((t >> 5) * 7)) & 0xFF);
        case 50:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 11) & 53)) ^ ((t >> 4) * 3)) & 0xFF);
        case 51:
            return static_cast<BYTE>((((t >> 3 | t * 17) & 127) ^ ((t >> 6) & 31)) & 0xFF);
        case 52:
            return static_cast<BYTE>(((t * ((t >> 6 | t >> 13) & 47)) + ((t >> 5) * 7)) & 0xFF);
        case 53:
            return static_cast<BYTE>((((t >> 4 | t * 19) & 127) ^ ((t >> 3) & 27)) & 0xFF);
        case 54:
            return static_cast<BYTE>(((t * ((t >> 8 | t >> 12) & 59)) ^ ((t >> 4) * 11)) & 0xFF);
        case 55:
            return static_cast<BYTE>((((t >> 2 | t * 23) & 127) ^ ((t >> 5) * 9)) & 0xFF);
        default:
            return static_cast<BYTE>(((t * ((t >> 7 | t >> 12) & 45)) ^ ((t >> 4) * 9)) & 0xFF);
    }
}

DWORD WINAPI AudioThread(LPVOID) {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = SAMPLE_RATE;
    wfx.wBitsPerSample = 8;
    wfx.nBlockAlign = wfx.nChannels * (wfx.wBitsPerSample / 8);
    wfx.nAvgBytesPerSec = SAMPLE_RATE * wfx.nBlockAlign;

    HWAVEOUT hWaveOut = nullptr;
    if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g_running = false;
        return 1;
    }

    BYTE buffers[NUM_BUFFERS][BUFFER_SAMPLES];
    WAVEHDR headers[NUM_BUFFERS] = {};
    unsigned int t = 0;

    for (int i = 0; i < NUM_BUFFERS; ++i) {
        int scene = g_effectIndex.load();
        for (DWORD s = 0; s < BUFFER_SAMPLES; ++s) {
            buffers[i][s] = bytebeatByScene(t++, scene);
        }
        headers[i].lpData = reinterpret_cast<LPSTR>(buffers[i]);
        headers[i].dwBufferLength = BUFFER_SAMPLES;
        waveOutPrepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
        waveOutWrite(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }

    int currentBuf = 0;
    while (g_running) {
        WAVEHDR* hdr = &headers[currentBuf];
        while (!(hdr->dwFlags & WHDR_DONE) && g_running) {
            Sleep(5);
        }
        if (!g_running) break;

        int scene = g_effectIndex.load();
        for (DWORD s = 0; s < BUFFER_SAMPLES; ++s) {
            buffers[currentBuf][s] = bytebeatByScene(t++, scene);
        }
        waveOutWrite(hWaveOut, hdr, sizeof(WAVEHDR));
        currentBuf = (currentBuf + 1) % NUM_BUFFERS;
    }

    waveOutReset(hWaveOut);
    for (int i = 0; i < NUM_BUFFERS; ++i) {
        waveOutUnprepareHeader(hWaveOut, &headers[i], sizeof(WAVEHDR));
    }
    waveOutClose(hWaveOut);
    return 0;
}

// Cua so "mvcqwerty.exe": bam X hoac Abort/Retry/Ignore deu KHONG dong cua so (tru khi giu ESC 1s)
LRESULT CALLBACK StickyDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            HINSTANCE hInst = GetModuleHandleA(nullptr);
            CreateWindowExA(
                0,
                "BUTTON",
                "Abort",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                28, 72, 92, 28,
                hwnd,
                reinterpret_cast<HMENU>(ID_BTN_ABORT),
                hInst,
                nullptr
            );

            CreateWindowExA(
                0,
                "BUTTON",
                "Retry",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                138, 72, 92, 28,
                hwnd,
                reinterpret_cast<HMENU>(ID_BTN_RETRY),
                hInst,
                nullptr
            );

            CreateWindowExA(
                0,
                "BUTTON",
                "Ignore",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                248, 72, 92, 28,
                hwnd,
                reinterpret_cast<HMENU>(ID_BTN_IGNORE),
                hInst,
                nullptr
            );
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            if (id == ID_BTN_ABORT || id == ID_BTN_RETRY || id == ID_BTN_IGNORE) {
                return 0;
            }
            break;
        }
        case WM_CLOSE: {
            return 0;
        }
        case WM_DESTROY: {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

// Tao va hien thi cua so "mvcqwerty.exe" (khong dong khi bam X)
HWND createStickyDialogWindow(HINSTANCE hInstance) {
    const char* kClassName = "MvcQwertyStickyDialogClass";

    WNDCLASSEXA wc = {};
    wc.cbSize = sizeof(WNDCLASSEXA);
    wc.lpfnWndProc = StickyDialogWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;
    RegisterClassExA(&wc);

    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    int winW = 374;
    int winH = 152;
    int winX = (sw > winW) ? ((sw - winW) / 2) : 40;
    int winY = (sh > winH) ? ((sh - winH) / 2) : 40;

    HWND hwnd = CreateWindowExA(
        WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,
        kClassName,
        kAppTitle,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        winX, winY, winW, winH,
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );

    if (hwnd) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    }
    return hwnd;
}

// Xu ly message cua cua so ma khong chan vong lap
void pumpDialogMessages(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    MSG msg = {};
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int) {
    int choice = MessageBoxA(
        nullptr,
        "Are you sure is safety",
        "Are you sure is safety",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2
    );

    if (choice != IDYES) {
        return 0;
    }

    enableHighDpiIfSupported();

    int errChoice = MessageBoxA(
        nullptr,
        "Cannot receive or access 'gdi32.dll'.\n"
        "The system failed to receive 'gdi32.dll' properly.\n\n"
        "Click OK to continue.",
        "gdi32.dll - Error",
        MB_OK | MB_ICONERROR
    );

    DWORD escHoldStart = 0;
    HWND hStickyDlg = nullptr;

    if (errChoice == IDOK) {
        hStickyDlg = createStickyDialogWindow(hInstance);
    }

    // Cho 0.35 giay (350ms) ke tu khi cua so hien len, cua so khong dong, van kiem tra giu ESC 1s
    DWORD dialogShownTick = GetTickCount();
    while (g_running && (GetTickCount() - dialogShownTick) < PRE_EFFECT_DELAY_MS) {
        pumpDialogMessages(hStickyDlg);
        if (updateEscHoldExit(escHoldStart)) {
            break;
        }
        Sleep(10);
    }

    if (!g_running) {
        if (hStickyDlg && IsWindow(hStickyDlg)) {
            DestroyWindow(hStickyDlg);
        }
        InvalidateRect(nullptr, nullptr, TRUE);
        return 0;
    }

    srand(static_cast<unsigned int>(time(nullptr)));

    int w = 0, h = 0;
    getScreenSizeCompat(w, h);

    HCURSOR hCursor = LoadCursor(nullptr, IDC_ARROW);

    HICON icons[] = {
        LoadIcon(nullptr, IDI_ERROR),
        LoadIcon(nullptr, IDI_WARNING),
        LoadIcon(nullptr, IDI_INFORMATION),
        LoadIcon(nullptr, IDI_QUESTION),
        LoadIcon(nullptr, IDI_APPLICATION)
    };
    constexpr int numIcons = sizeof(icons) / sizeof(icons[0]);

    const char* texts[] = {
        "No way Out!",
        "R.I.P PC",
        "You do it",
        "Only Virus",
        "SYSTEM ERROR"
    };
    constexpr int numTexts = sizeof(texts) / sizeof(texts[0]);

    HFONT hBigFont = CreateFontA(
        34, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Arial"
    );

    HFONT hFinaleFont = CreateFontA(
        26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Consolas"
    );

    BouncingBall balls2[2];
    balls2[0] = { static_cast<float>(w) * 0.3f, static_cast<float>(h) * 0.35f, 10.5f, 8.5f, 36, 0.0f };
    balls2[1] = { static_cast<float>(w) * 0.7f, static_cast<float>(h) * 0.65f, -9.5f, 11.0f, 36, 180.0f };

    BouncingBall ball5 = { static_cast<float>(w / 2), static_cast<float>(h / 2), 11.0f, 9.0f, 42, 0.0f };

    float cubeAx = 0.4f, cubeAy = 0.6f, cubeAz = 0.2f;
    float polyRotAngle = 0.0f;
    float wavePhase = 0.0f;
    float sphereAngle = 0.0f;
    float bgHue = 0.0f;
    float washHue = 0.0f;
    float gridAngle = 0.0f;
    int gridMode = 0;
    float warpPhase = 0.0f;
    int paletteIdx = 0;
    float vid1Phase = 0.0f;
    int vid1Step = 0;
    float vid2Phase = 0.0f;
    float vid2Hue = 0.0f;
    float vid3Phase = 0.0f;
    float vid3Hue = 0.0f;
    float vid4Hue = 0.0f;
    float vid6Phase = 0.0f;
    float vid6Hue = 0.0f;
    float finalePhase = 0.0f;
    float finaleHue = 0.0f;
    float triTrailPhase = 0.0f;
    float triGridPhase = 0.0f;
    float triScanPhase = 0.0f;
    float tri24Phase = 0.0f, tri24Hue = 0.0f;
    float tri25Phase = 0.0f, tri25Hue = 60.0f;
    float tri26Phase = 0.0f, tri26Hue = 120.0f;
    float tri27Phase = 0.0f, tri27Hue = 180.0f;
    float extra28Phase = 0.0f, extra28Hue = 240.0f;
    float extra29Phase = 0.0f, extra29Hue = 120.0f;
    float extra30Phase = 0.0f, extra30Hue = 300.0f;
    float ico31Phase = 0.0f;
    float ico32Phase = 0.0f, ico32Hue = 40.0f;
    float ico33Phase = 0.0f, ico33Hue = 110.0f;
    float ico34Phase = 0.0f, ico34Hue = 190.0f;
    float ico35Phase = 0.0f, ico35Hue = 260.0f;
    float ico36Phase = 0.0f, ico36Hue = 330.0f;
    float btf37Phase = 0.0f, btf37Hue = 20.0f;
    float btf38Phase = 0.0f, btf38Hue = 85.0f;
    float btf39Phase = 0.0f, btf39Hue = 150.0f;
    float btf40Phase = 0.0f, btf40Hue = 215.0f;
    float btf41Phase = 0.0f, btf41Hue = 275.0f;
    float btf42Phase = 0.0f, btf42Hue = 315.0f;
    float btf43Phase = 0.0f, btf43Hue = 350.0f;
    float he44Phase = 0.0f, he44Hue = 45.0f;
    float vid45Phase = 0.0f, vid45Hue = 30.0f;
    float vid46Phase = 0.0f, vid46Hue = 95.0f;
    float vid47Phase = 0.0f, vid47Hue = 165.0f;
    float vid48Phase = 0.0f, vid48Hue = 235.0f;
    float vid49Phase = 0.0f, vid49Hue = 305.0f;
    float nz50Phase = 0.0f, nz50Hue = 25.0f;
    float nz51Phase = 0.0f, nz51Hue = 80.0f;
    float nz52Phase = 0.0f, nz52Hue = 140.0f;
    float nz53Phase = 0.0f, nz53Hue = 200.0f;
    float nz54Phase = 0.0f, nz54Hue = 265.0f;
    float nz55Phase = 0.0f, nz55Hue = 325.0f;
    float globalWavePhase = 0.0f;
    int frameTick = 0;

    HANDLE hAudio = CreateThread(nullptr, 0, AudioThread, nullptr, 0, nullptr);
    DWORD startTick = GetTickCount();
    int lastScene = -1;

    while (g_running) {
        pumpDialogMessages(hStickyDlg);

        if (updateEscHoldExit(escHoldStart)) {
            break;
        }

        DWORD elapsed = GetTickCount() - startTick;
        int scene = static_cast<int>(elapsed / SCENE_DURATION_MS);

        if (scene >= NUM_EFFECTS) {
            g_running = false;
            break;
        }

        g_effectIndex.store(scene);

        if (scene != lastScene) {
            lastScene = scene;
            InvalidateRect(nullptr, nullptr, TRUE);
        }

        HDC hdc = GetDC(nullptr);
        if (hdc) {
            switch (scene) {
                case 0: {
                    for (int p = 0; p < 3; ++p) {
                        int nPts = 3 + (rand() % 3);
                        POINT pts[5];
                        for (int k = 0; k < nPts; ++k) {
                            pts[k].x = rand() % w;
                            pts[k].y = rand() % h;
                        }

                        float hue = static_cast<float>((rand() % 90) - 20);
                        HBRUSH hBrush = CreateSolidBrush(hsvToColorRef(hue, 1.0f, 1.0f));
                        HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
                        HGDIOBJ oldPen = SelectObject(hdc, GetStockObject(NULL_PEN));
                        Polygon(hdc, pts, nPts);
                        SelectObject(hdc, oldPen);
                        SelectObject(hdc, oldBrush);
                        DeleteObject(hBrush);
                    }
                    break;
                }
                case 1: {
                    float angle = 0.025f;
                    float cosA = cosf(angle), sinA = sinf(angle);
                    float scale = 0.985f;
                    float cx = static_cast<float>(w) * 0.5f;
                    float cy = static_cast<float>(h) * 0.5f;

                    POINT dstPts[3];
                    dstPts[0].x = static_cast<LONG>(cx + ((-cx) * scale) * cosA - ((-cy) * scale) * sinA);
                    dstPts[0].y = static_cast<LONG>(cy + ((-cx) * scale) * sinA + ((-cy) * scale) * cosA);
                    dstPts[1].x = static_cast<LONG>(cx + ((cx) * scale) * cosA - ((-cy) * scale) * sinA);
                    dstPts[1].y = static_cast<LONG>(cy + ((cx) * scale) * sinA + ((-cy) * scale) * cosA);
                    dstPts[2].x = static_cast<LONG>(cx + ((-cx) * scale) * cosA - ((cy) * scale) * sinA);
                    dstPts[2].y = static_cast<LONG>(cy + ((-cx) * scale) * sinA + ((cy) * scale) * cosA);

                    PlgBlt(hdc, dstPts, hdc, 0, 0, w, h, nullptr, 0, 0);
                    updateAndDrawBall(hdc, balls2[0], w, h, 5.0f);
                    updateAndDrawBall(hdc, balls2[1], w, h, -5.0f);
                    break;
                }
                case 2: {
                    drawBlockSmearEffect(hdc, w, h);
                    break;
                }
                case 3: {
                    int dx = (rand() % 13) - 6;
                    BitBlt(hdc, dx, 0, w, h, hdc, 0, 0, SRCCOPY);
                    if ((rand() % 20) == 0) {
                        BitBlt(hdc, 0, 0, w, h, hdc, 0, 0, NOTSRCCOPY);
                    }
                    for (int n = 0; n < 24; ++n) {
                        SetPixel(hdc, rand() % w, rand() % h, (rand() % 2) ? RGB(110, 110, 110) : RGB(190, 190, 190));
                    }
                    cubeAx += 0.045f;
                    cubeAy += 0.065f;
                    cubeAz += 0.03f;
                    drawRedWireframeCube(hdc, static_cast<int>(w * 0.85f), static_cast<int>(h * 0.22f), 75.0f, cubeAx, cubeAy, cubeAz);
                    break;
                }
                case 4: {
                    int smearX = static_cast<int>(ball5.vx * 0.45f);
                    int smearY = static_cast<int>(ball5.vy * 0.45f);
                    BitBlt(hdc, smearX, smearY, w, h, hdc, 0, 0, SRCCOPY);
                    updateAndDrawBall(hdc, ball5, w, h, 6.0f);
                    break;
                }
                case 5: {
                    int pullX = (rand() % 19) - 9;
                    int pullY = (rand() % 13) - 6;
                    BitBlt(hdc, pullX, pullY, w, h, hdc, 0, 0, SRCCOPY);

                    for (int k = 0; k < 3; ++k) {
                        int bx = rand() % w;
                        int by = rand() % h;
                        int bw = (rand() % (w / 3)) + 40;
                        int bh = (rand() % 40) + 8;
                        HBRUSH hBrush = CreateSolidBrush(RGB((rand() % 2) * 255, (rand() % 2) * 255, (rand() % 2) * 255));
                        HGDIOBJ oldBrush = SelectObject(hdc, hBrush);
                        PatBlt(hdc, bx, by, bw, bh, PATINVERT);
                        SelectObject(hdc, oldBrush);
                        DeleteObject(hBrush);
                    }

                    HGDIOBJ oldFont = SelectObject(hdc, hBigFont);
                    SetBkMode(hdc, TRANSPARENT);
                    SetTextColor(hdc, RGB((rand() % 2) * 255, (rand() % 2) * 255, (rand() % 2) * 255));
                    const char* msg = texts[rand() % numTexts];
                    safeDrawTextA(hdc, rand() % (w > 180 ? w - 180 : 1), rand() % (h > 50 ? h - 50 : 1), msg);
                    SelectObject(hdc, oldFont);

                    for (int j = 0; j < 2; ++j) {
                        DrawIcon(hdc, rand() % w, rand() % h, icons[rand() % numIcons]);
                    }
                    break;
                }
                case 6: {
                    drawConcentricPolygonsScene(hdc, w, h, polyRotAngle);
                    break;
                }
                case 7: {
                    drawWaveBandsScene(hdc, w, h, wavePhase);
                    break;
                }
                case 8: {
                    drawSphereClusterScene(hdc, w, h, sphereAngle, bgHue);
                    break;
                }
                case 9: {
                    drawColorWashAndVerticalSmear(hdc, w, h, washHue);
                    break;
                }
                case 10: {
                    drawGridAndDotSphereScene(hdc, w, h, gridAngle, gridMode);
                    break;
                }
                case 11: {
                    drawLeftDriftSmearScene(hdc, w, h);
                    break;
                }
                case 12: {
                    drawChevronWarpAndSphereScene(hdc, w, h, warpPhase);
                    break;
                }
                case 13: {
                    drawThermalShiftScene(hdc, w, h, paletteIdx);
                    break;
                }
                case 14: {
                    drawWaveTunnelAndIconRibbonScene(hdc, w, h, vid1Phase, vid1Step);
                    break;
                }
                case 15: {
                    drawConcentricMosaicAndStripesScene(hdc, w, h, vid2Phase, vid2Hue);
                    break;
                }
                case 16: {
                    drawFilamentWaveAndDiagonalTrailScene(hdc, w, h, vid3Phase, vid3Hue);
                    break;
                }
                case 17: {
                    drawColorNoiseAndTileShiftScene(hdc, w, h, vid4Hue);
                    break;
                }
                case 18: {
                    drawPieSectorAndRainbowRippleScene(hdc, w, h, vid6Phase, vid6Hue);
                    break;
                }
                case 19: {
                    drawScene20VideoFinale(hdc, hFinaleFont, w, h, finalePhase, finaleHue);
                    break;
                }
                case 20: {
                    drawTriStaticNoiseScene(hdc, w, h);
                    break;
                }
                case 21: {
                    drawTriCrossTrailScene(hdc, w, h, triTrailPhase);
                    break;
                }
                case 22: {
                    drawTriCrossGridScene(hdc, w, h, triGridPhase);
                    break;
                }
                case 23: {
                    drawTriColorScanlinesScene(hdc, w, h, triScanPhase);
                    break;
                }
                case 24: {
                    drawTrichloroRainbowWarpScene(hdc, w, h, tri24Phase, tri24Hue);
                    break;
                }
                case 25: {
                    drawTrichloroWaveGridSmearScene(hdc, w, h, tri25Phase, tri25Hue);
                    break;
                }
                case 26: {
                    drawTrichloroDotsAndZigzagScene(hdc, w, h, tri26Phase, tri26Hue);
                    break;
                }
                case 27: {
                    drawTrichloroColorFlashScene(hdc, w, h, tri27Phase, tri27Hue);
                    break;
                }
                case 28: {
                    drawExtraCompatScene(hdc, w, h, extra28Phase, extra28Hue);
                    break;
                }
                case 29: {
                    drawCompatSubSceneA(hdc, w, h, extra29Phase, extra29Hue);
                    break;
                }
                case 30: {
                    drawCompatSubSceneB(hdc, w, h, extra30Phase, extra30Hue);
                    break;
                }
                case 31: {
                    drawIcoIconSmearScene(hdc, icons, numIcons, w, h, ico31Phase);
                    break;
                }
                case 32: {
                    drawIcoTiltAndSpeckleScene(hdc, w, h, ico32Phase, ico32Hue);
                    break;
                }
                case 33: {
                    drawIcoRainbowBandAndIconsScene(hdc, icons, numIcons, w, h, ico33Phase, ico33Hue);
                    break;
                }
                case 34: {
                    drawIcoVerticalSliceInvertScene(hdc, w, h, ico34Phase, ico34Hue);
                    break;
                }
                case 35: {
                    drawIcoSymmetryRingsScene(hdc, w, h, ico35Phase, ico35Hue);
                    break;
                }
                case 36: {
                    drawIcoFinaleChaosScene(hdc, icons, numIcons, w, h, ico36Phase, ico36Hue);
                    break;
                }
                case 37: {
                    drawBtfTileInvertAndBandScene(hdc, w, h, btf37Phase, btf37Hue);
                    break;
                }
                case 38: {
                    drawBtfFloatingCaptionsAndBarsScene(hdc, hFinaleFont, w, h, btf38Phase, btf38Hue);
                    break;
                }
                case 39: {
                    drawBtfHorizontalStretchScene(hdc, w, h, btf39Phase, btf39Hue);
                    break;
                }
                case 40: {
                    drawBtfNestedRingsSmearScene(hdc, w, h, btf40Phase, btf40Hue);
                    break;
                }
                case 41: {
                    drawBtfCenterJitterRainbowScene(hdc, w, h, btf41Phase, btf41Hue);
                    break;
                }
                case 42: {
                    drawBtfCrossGridFlashScene(hdc, w, h, btf42Phase, btf42Hue);
                    break;
                }
                case 43: {
                    drawBtfFinalOverdriveScene(hdc, icons, numIcons, w, h, btf43Phase, btf43Hue);
                    break;
                }
                case 44: {
                    drawHe0450StyleScene(hdc, hFinaleFont, w, h, he44Phase, he44Hue);
                    break;
                }
                case 45: {
                    drawVidSegment0015ColorBlocksScene(hdc, w, h, vid45Phase, vid45Hue);
                    break;
                }
                case 46: {
                    drawVidSegment0046SmearFreezeScene(hdc, w, h, vid46Phase, vid46Hue);
                    break;
                }
                case 47: {
                    drawVidSegment0118WhiteFlashRaysScene(hdc, w, h, vid47Phase, vid47Hue);
                    break;
                }
                case 48: {
                    drawVidSegment0149SwirlCornerScene(hdc, w, h, vid48Phase, vid48Hue);
                    break;
                }
                case 49: {
                    drawVidSegment0221HighNoiseClimaxScene(hdc, w, h, vid49Phase, vid49Hue);
                    break;
                }
                case 50: {
                    drawNzSegment0024SwirlWarpScene(hdc, w, h, nz50Phase, nz50Hue);
                    break;
                }
                case 51: {
                    drawNzSegment0103ScanNoiseScene(hdc, w, h, nz51Phase, nz51Hue);
                    break;
                }
                case 52: {
                    drawNzSegment0203DiagonalGridNoiseScene(hdc, w, h, nz52Phase, nz52Hue);
                    break;
                }
                case 53: {
                    drawNzSegment0234MosaicCenterScene(hdc, w, h, nz53Phase, nz53Hue);
                    break;
                }
                case 54: {
                    drawNzSegment0304HeavySpeckleStreaksScene(hdc, w, h, nz54Phase, nz54Hue);
                    break;
                }
                case 55: {
                    drawNzSegment0434RainbowClimaxScene(hdc, w, h, nz55Phase, nz55Hue);
                    break;
                }
            }

            drawGlobalWaveAndCursorEffect(hdc, hCursor, w, h, globalWavePhase, frameTick);
            ReleaseDC(nullptr, hdc);
        }

        Sleep(45);
    }

    if (hStickyDlg && IsWindow(hStickyDlg)) {
        DestroyWindow(hStickyDlg);
    }
    if (hFinaleFont) {
        DeleteObject(hFinaleFont);
    }
    if (hBigFont) {
        DeleteObject(hBigFont);
    }
    if (hAudio) {
        WaitForSingleObject(hAudio, 2000);
        CloseHandle(hAudio);
    }

    InvalidateRect(nullptr, nullptr, TRUE);
    return 0;
}