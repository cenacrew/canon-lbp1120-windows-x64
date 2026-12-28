// Accès USB à la LBP-1120 via usbprint.sys, et page de test.
#pragma once
#include <winsock2.h>
void logf(const char* fmt, ...);
// lbp1120test - test USB direct de la Canon LBP-1120 (CAPT v1) sous Windows 64 bits.
// S'appuie sur libcapt (c) 2025 Andrey Antufyev, licence BSD 2 clauses.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include <initguid.h>
#include <setupapi.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>
#include "libcapt/BasicCaptPrinter.hpp"
#include "libcapt/Compression/ScoaStreambuf.hpp"
#include "libcapt/Utility/BufferedPage.hpp"
#undef ERROR
using namespace Capt;
using namespace std::chrono_literals;

DEFINE_GUID(GUID_USBPRINT, 0x28d78fad, 0x5a12, 0x11d1, 0xae, 0x5b, 0x00, 0x00, 0xf8, 0x03, 0xa8, 0xc2);
#define IOCTL_GET_1284_ID CTL_CODE(FILE_DEVICE_UNKNOWN, 13, METHOD_BUFFERED, FILE_ANY_ACCESS)

static std::atomic<bool> g_stop{false};
struct Stop { bool stop_requested() const noexcept { return g_stop.load(); } };
static BOOL WINAPI onCtrl(DWORD) { g_stop = true; return TRUE; }

static std::runtime_error winErr(const char* what, DWORD e) {
    return std::runtime_error(std::string(what) + " (erreur Windows " + std::to_string(e) + ")");
}

class Usb {
    HANDLE h = INVALID_HANDLE_VALUE, ev = nullptr;
    // Renvoie false si delai depasse
    bool finish(OVERLAPPED& ov, BOOL ok, DWORD& n, DWORD ms, const char* what) {
        if (!ok) {
            DWORD e = GetLastError();
            if (e != ERROR_IO_PENDING) throw winErr(what, e);
            if (WaitForSingleObject(ev, ms) != WAIT_OBJECT_0) {
                CancelIoEx(h, &ov);
                if (GetOverlappedResult(h, &ov, &n, TRUE)) return true; // termine entre-temps
                n = 0;
                return false;
            }
        }
        if (!GetOverlappedResult(h, &ov, &n, TRUE)) throw winErr(what, GetLastError());
        return true;
    }
public:
    Usb() = default;
    Usb(const Usb&) = delete;
    ~Usb() { close(); if (ev) CloseHandle(ev); }
    void close() { if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); h = INVALID_HANDLE_VALUE; } }
    DWORD open(const std::string& path) {
        if (!ev) ev = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        h = CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        return h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    }
    std::string deviceId() {
        unsigned char b[1024] = {};
        OVERLAPPED ov{}; ov.hEvent = ev; ResetEvent(ev);
        DWORD n = 0;
        BOOL ok = DeviceIoControl(h, IOCTL_GET_1284_ID, nullptr, 0, b, sizeof b, nullptr, &ov);
        try { if (!finish(ov, ok, n, 5000, "lecture identifiant")) return ""; } catch (std::exception&) { return ""; }
        return n > 2 ? std::string(reinterpret_cast<char*>(b) + 2, strnlen(reinterpret_cast<char*>(b) + 2, n - 2)) : "";
    }
    DWORD read(char* p, DWORD len, DWORD ms) {
        auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (true) {
            auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
            if (left <= 0) return 0;
            OVERLAPPED ov{}; ov.hEvent = ev; ResetEvent(ev);
            DWORD n = 0;
            BOOL ok = ReadFile(h, p, len, nullptr, &ov);
            if (!finish(ov, ok, n, static_cast<DWORD>(left), "lecture USB")) return 0;
            if (n) return n;
            Sleep(5); // usbprint peut rendre 0 octet quand rien n'est pret
        }
    }
    void write(const char* p, DWORD len) {
        while (len) {
            OVERLAPPED ov{}; ov.hEvent = ev; ResetEvent(ev);
            DWORD n = 0;
            BOOL ok = WriteFile(h, p, len, nullptr, &ov);
            if (!finish(ov, ok, n, 15000, "ecriture USB") || n == 0) throw std::runtime_error("ecriture USB : delai depasse");
            p += n; len -= n;
        }
    }
};

class UsbBuf : public std::streambuf {
    Usb& u; std::vector<char> r, w;
    int_type overflow(int_type c) override {
        sync();
        if (!traits_type::eq_int_type(c, traits_type::eof())) { *pptr() = traits_type::to_char_type(c); pbump(1); }
        return traits_type::not_eof(c);
    }
    int_type underflow() override {
        DWORD n = u.read(r.data(), static_cast<DWORD>(r.size()), 5000);
        if (!n) throw std::runtime_error("l'imprimante ne repond pas (delai depasse)");
        setg(r.data(), r.data(), r.data() + n);
        return traits_type::to_int_type(*gptr());
    }
    int sync() override {
        if (pptr() != pbase()) { u.write(pbase(), static_cast<DWORD>(pptr() - pbase())); setp(w.data(), w.data() + w.size()); }
        return 0;
    }
public:
    explicit UsbBuf(Usb& u) : u(u), r(1024), w(65536) { setp(w.data(), w.data() + w.size()); }
};

static std::vector<std::string> usbPrinters() {
    std::vector<std::string> out;
    HDEVINFO di = SetupDiGetClassDevsA(&GUID_USBPRINT, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (di == INVALID_HANDLE_VALUE) return out;
    SP_DEVICE_INTERFACE_DATA d{}; d.cbSize = sizeof d;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(di, nullptr, &GUID_USBPRINT, i, &d); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailA(di, &d, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<char> b(need);
        auto* det = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(b.data());
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (SetupDiGetDeviceInterfaceDetailA(di, &d, det, need, nullptr, nullptr)) out.emplace_back(det->DevicePath);
    }
    SetupDiDestroyDeviceInfoList(di);
    return out;
}

static bool findPrinter(Usb& u) {
    auto list = usbPrinters();
    logf("Imprimantes USB vues par Windows : %u\n", static_cast<unsigned>(list.size()));
    for (auto& p : list) {
        logf("- %s\n", p.c_str());
        if (DWORD e = u.open(p)) { logf("  ouverture impossible (erreur Windows %lu)\n", e); continue; }
        std::string id = u.deviceId();
        logf("  identifiant : %s\n", id.empty() ? "(illisible)" : id.c_str());
        // Jamais de commande CAPT vers une autre imprimante que la cible.
        if (id.find("1120") != std::string::npos && id.find("CAPT") != std::string::npos) return true;
        u.close();
    }
    return false;
}

constexpr int W = 4960, H = 7014; // A4 a 600 dpi
struct MemBuf : std::streambuf { MemBuf(std::vector<char>& v) { setg(v.data(), v.data(), v.data() + v.size()); } };

static std::vector<char> testPage() {
    struct { BITMAPINFOHEADER h; RGBQUAD c[2]; } bi{};
    bi.h.biSize = sizeof bi.h; bi.h.biWidth = W; bi.h.biHeight = -H; bi.h.biPlanes = 1; bi.h.biBitCount = 1;
    bi.c[0] = {255, 255, 255, 0}; bi.c[1] = {0, 0, 0, 0}; // bit 1 = noir
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bmp) throw std::runtime_error("creation de la page de test impossible");
    HGDIOBJ oldB = SelectObject(dc, bmp);
    RECT all{0, 0, W, H}; FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    auto box = [&](int x0, int y0, int x1, int y1) { RECT r{x0, y0, x1, y1}; FillRect(dc, &r, black); };
    box(300, 300, W - 300, 308); box(300, H - 308, W - 300, H - 300);
    box(300, 300, 308, H - 300); box(W - 308, 300, W - 300, H - 300);
    SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(0, 0, 0));
    auto text = [&](int y, int px, const wchar_t* s) {
        HFONT f = CreateFontW(-px, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Arial");
        HGDIOBJ o = SelectObject(dc, f);
        TextOutW(dc, 500, y, s, lstrlenW(s));
        SelectObject(dc, o); DeleteObject(f);
    };
    text(600, 260, L"Canon LBP-1120");
    text(950, 160, L"Test sous Windows 64 bits");
    text(1300, 100, L"Accents : \u00e9 \u00e8 \u00e0 \u00e7 \u00f9 \u0153 \u20ac");
    text(1500, 80, L"Le cadre doit \u00eatre droit et complet sur les 4 c\u00f4t\u00e9s.");
    for (int i = 0; i < 12; i++) box(500 + i * 160, 1900, 500 + i * 160 + 2 + i * 6, 2500);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) if ((x + y) & 1) box(500 + x * 100, 2800 + y * 100, 600 + x * 100, 2900 + y * 100);
    GdiFlush();
    const int stride = ((W + 31) / 32) * 4, line = W / 8;
    std::vector<char> out(static_cast<size_t>(line) * H);
    for (int y = 0; y < H; y++) std::memcpy(&out[static_cast<size_t>(y) * line], static_cast<char*>(bits) + static_cast<size_t>(y) * stride, line);
    SelectObject(dc, oldB); DeleteObject(bmp); DeleteDC(dc);
    return out;
}

