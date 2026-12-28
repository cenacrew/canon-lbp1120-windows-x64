// lbp1120 - service d'impression pour Canon LBP-1120 (CAPT v1), Windows 10/11 x64.
// Windows -> pilote PostScript -> 127.0.0.1:9100 -> Ghostscript (1 bit, 600 dpi) -> libcapt -> USB.
// Utilise libcapt (c) 2025 Andrey Antufyev, licence BSD 2 clauses.
#include "usb.hpp"
#include <ws2tcpip.h>
#include <wtsapi32.h>
#include <algorithm>
#include <condition_variable>
#include <cstdarg>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
namespace fs = std::filesystem;
using Printer = BasicCaptPrinter<Stop>;
using Clock = std::chrono::steady_clock;

constexpr auto GIVE_UP = 30min;               // attente maximale d'une intervention (papier, bourrage...)
constexpr unsigned long long MAX_JOB = 1ull << 30;
static const wchar_t* SVC = L"LBP1120";
static bool g_service = false;
static fs::path g_data, g_spool;

// ---------- Journal et messages ----------
static std::mutex g_logMx;
void logf(const char* fmt, ...) {
    char msg[2048];
    va_list a; va_start(a, fmt); std::vsnprintf(msg, sizeof msg, fmt, a); va_end(a);
    std::string s(msg);
    while (!s.empty() && s.back() == '\n') s.pop_back();
    SYSTEMTIME t; GetLocalTime(&t);
    std::lock_guard l(g_logMx);
    if (!g_service) std::printf("%s\n", s.c_str());
    if (g_data.empty()) return;
    fs::path f = g_data / L"journal.txt";
    std::error_code ec;
    if (fs::file_size(f, ec) > 1000000 && !ec) fs::rename(f, g_data / L"journal.ancien.txt", ec);
    if (FILE* o = _wfopen(f.c_str(), L"ab")) {
        std::fprintf(o, "%04d-%02d-%02d %02d:%02d:%02d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, s.c_str());
        std::fclose(o);
    }
}
static std::wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n); return w;
}
// Affiche une fenêtre à l'utilisateur connecté (un service n'a pas de bureau).
static void notify(const std::string& s) {
    logf("MESSAGE : %s", s.c_str());
    if (!g_service) return;
    DWORD sid = WTSGetActiveConsoleSessionId(), resp = 0;
    if (sid == 0xFFFFFFFF) return;
    std::wstring title = L"Imprimante Canon LBP-1120", m = wide(s);
    WTSSendMessageW(WTS_CURRENT_SERVER_HANDLE, sid, title.data(), (DWORD)(title.size() * 2), m.data(), (DWORD)(m.size() * 2),
                    MB_OK | MB_ICONWARNING, 0, &resp, FALSE);
}

// ---------- État ----------
struct Reason { const char* text; bool user; }; // user : une action humaine est nécessaire
static Reason why(const ExtendedStatus& s) {
    auto has = [&](EngineReadyStatus f) { return (s.Engine & f) != 0; };
    if (has(EngineReadyStatus::SERVICE_CALL)) return {"Panne matérielle signalée par l'imprimante. Éteignez-la puis rallumez-la.", true};
    if (has(EngineReadyStatus::DOOR_OPEN)) return {"Le capot est ouvert. Refermez-le pour continuer l'impression.", true};
    if (has(EngineReadyStatus::NO_CARTRIDGE)) return {"La cartouche de toner est absente ou mal enfoncée.", true};
    if (has(EngineReadyStatus::JAM)) return {"Bourrage papier. Ouvrez le capot, retirez la feuille coincée puis refermez.", true};
    if (has(EngineReadyStatus::NO_PRINT_PAPER)) return {"Il n'y a plus de papier. Remettez des feuilles A4, l'impression reprendra toute seule.", true};
    if (has(EngineReadyStatus::CLEANING)) return {"Nettoyage en cours.", false};
    if (has(EngineReadyStatus::TEST_PRINTING)) return {"Page de test interne en cours.", false};
    if (has(EngineReadyStatus::WAITING)) return {"Préchauffage.", false};
    if (s.Ready() && s.PaperAvailableBits == 0) return {"Il n'y a plus de papier. Remettez des feuilles A4, l'impression reprendra toute seule.", true};
    return {s.Ready() ? "Prête." : "Imprimante pas prête.", false};
}
static void dump(const ExtendedStatus& s) {
    logf("État : %s [basic=%02x aux=%02x ctrl=%02x moteur=%04x papier=%x pages=%u/%u/%u/%u]", why(s).text,
         (unsigned)s.Basic, (unsigned)s.Aux, (unsigned)s.Controller, (unsigned)s.Engine, (unsigned)s.PaperAvailableBits,
         (unsigned)s.Start, (unsigned)s.Printing, (unsigned)s.Shipped, (unsigned)s.Printed);
}

// ---------- Impression ----------
class Job {
    Printer& pr;
    const char* last = nullptr;
    Clock::time_point since = Clock::now();

    // Relit l'état jusqu'à ce que done() soit vrai, en prévenant l'utilisateur si besoin.
    template<class F> ExtendedStatus until(F done, bool clear) {
        since = Clock::now();
        while (true) {
            if (g_stop) throw std::runtime_error("arrêt demandé");
            auto s = pr.GetStatus();
            if (s.ServiceCall()) throw std::runtime_error(why(s).text);
            if (done(s)) { last = nullptr; return s; }
            bool blocked = !s.Ready() || s.PaperAvailableBits == 0;
            if (blocked) {
                Reason r = why(s);
                if (r.text != last) { last = r.text; dump(s); if (r.user) notify(r.text); }
                if (clear && s.ClearErrorNeeded()) pr.ClearError(&s);
            }
            if (Clock::now() - since > GIVE_UP) throw std::runtime_error("aucune intervention depuis 30 minutes, document abandonné");
            std::this_thread::sleep_for(1s);
        }
    }
    ExtendedStatus waitEnd() { return until([](const ExtendedStatus& s) { return !s.IsPrinting(); }, false); }

    void goOnline(unsigned n) {
        for (int i = 0; i < 30; i++) {
            auto s = until([](const ExtendedStatus& s) { return s.Ready() && s.PaperAvailableBits != 0; }, true);
            if ((s.Online() && s.Start == n) || pr.GoOnline(n)) return;
            std::this_thread::sleep_for(1s);
        }
        throw std::runtime_error("l'imprimante refuse de passer en ligne");
    }
    static void check(const ExtendedStatus& s) {
        if (s.VideoDataError()) { dump(s); throw std::runtime_error("données d'image refusées par l'imprimante"); }
    }
public:
    explicit Job(Printer& p) : pr(p) {}
    // Même logique de reprise que l'exemple printpbm de libcapt.
    void write(Utility::BufferedPage& page, Utility::BufferedPage* prev) {
        auto redo = ReprintStatus::None;
        for (int attempt = 0; attempt < 10; attempt++) { // jamais de feuilles à l'infini
            bool usePrev = prev && redo == ReprintStatus::Prev;
            auto& p = usePrev ? *prev : page;
            p.pubseekpos(0);
            goOnline(p.PageNumber);
            logf("Envoi de la page %u%s", p.PageNumber + 1, redo == ReprintStatus::None ? "" : " (reprise)");
            if (pr.WriteVideoData(Stop{}, p.Params, p)) {
                if (!usePrev) return;
                redo = ReprintStatus::None;
                continue;
            }
            auto s = waitEnd();
            check(s);
            redo = s.GetReprintStatus();
            std::this_thread::sleep_for(1s);
        }
        throw std::runtime_error("trop d'essais sur la même page");
    }
    void finish(Utility::BufferedPage& page) {
        for (int i = 0; i < 10; i++) {
            std::this_thread::sleep_for(1s);
            auto s = waitEnd();
            check(s);
            if (s.GetReprintStatus() == ReprintStatus::None) return;
            write(page, nullptr);
        }
        throw std::runtime_error("la dernière page n'est pas confirmée");
    }
};

// next(n, out) remplit la page n (W/8*H octets, 1 = noir) ; false = fin du document.
template<class F> static void printPages(F next) {
    Usb usb;
    auto t0 = Clock::now();
    for (bool told = false; !findPrinter(usb); std::this_thread::sleep_for(3s)) {
        if (g_stop) throw std::runtime_error("arrêt demandé");
        if (!g_service) throw std::runtime_error("LBP-1120 introuvable (éteinte ou débranchée ?)");
        if (!told) { notify("Imprimante introuvable. Vérifiez qu'elle est allumée et que le câble USB est branché, l'impression partira toute seule."); told = true; }
        if (Clock::now() - t0 > GIVE_UP) throw std::runtime_error("imprimante introuvable depuis 30 minutes, document abandonné");
    }
    char junk[1024]; while (usb.read(junk, sizeof junk, 200)) {}
    UsbBuf buf(usb);
    std::iostream io(&buf);
    io.exceptions(std::ios::badbit | std::ios::failbit | std::ios::eofbit);
    Printer pr(io);
    pr.ReserveUnit();
    try {
        pr.ClearError();
        Job job(pr);
        Utility::BufferedPage prev;
        std::vector<char> raw;
        unsigned n = 0;
        for (; next(n, raw); n++) {
            PageParams pp{.PaperSize = 0x09, .TonerDensity = 0x3f, .Mode = 0, .Resolution = ResolutionIdx::RES_600,
                .SmoothEnable = true, .TonerSaving = false, .MarginLeft = 1, .MarginTop = 1,
                .ImageLineSize = W / 8, .ImageLines = H, .PaperWidth = W, .PaperHeight = H};
            MemBuf mb(raw);
            Compression::ScoaStreambuf ss(mb, pp.ImageLineSize, pp.ImageLines);
            Utility::BufferedPage page(n, pp, &ss);
            job.write(page, n ? &prev : nullptr);
            // La page doit être entièrement en mémoire avant que ss/mb disparaissent.
            prev = std::move(page);
        }
        if (n) job.finish(prev);
        logf("Impression terminée : %u page(s)", n);
    } catch (...) { try { pr.GoOffline(); } catch (...) {} try { pr.ReleaseUnit(); } catch (...) {} throw; }
    try { pr.GoOffline(); } catch (std::exception& e) { logf("Note : %s", e.what()); }
    pr.ReleaseUnit();
}

// ---------- Ghostscript ----------
static fs::path exeDir() { wchar_t b[MAX_PATH * 4]; DWORD n = GetModuleFileNameW(nullptr, b, MAX_PATH * 4); return fs::path(std::wstring(b, n)).parent_path(); }
static fs::path pagePath(const fs::path& dir, unsigned n) { wchar_t b[32]; swprintf(b, 32, L"page-%05u.pbm", n + 1); return dir / b; }

static void rasterize(const fs::path& in, const fs::path& dir) {
    fs::path gs = exeDir() / L"gs" / L"bin" / L"gswin64c.exe";
    if (!fs::exists(gs)) throw std::runtime_error("Ghostscript manquant à côté du programme (dossier gs)");
    std::wstring cmd = L"\"" + gs.wstring() + L"\" -q -dBATCH -dNOPAUSE -dSAFER -sDEVICE=pbmraw -r600 -sPAPERSIZE=a4 -dFIXEDMEDIA -dPSFitPage"
        L" -sOutputFile=\"" + (dir / L"page-%05d.pbm").wstring() + L"\" \"" + in.wstring() + L"\"";
    SetEnvironmentVariableW(L"TEMP", dir.c_str()); SetEnvironmentVariableW(L"TMP", dir.c_str());
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    fs::path err = dir / L"gs.txt";
    HANDLE o = CreateFileW(err.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, nullptr);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = nul; si.hStdOutput = o; si.hStdError = o;
    wchar_t desk[1] = L""; si.lpDesktop = g_service ? desk : nullptr;
    PROCESS_INFORMATION pi{};
    BOOL ok; DWORD e = 0;
    if (g_service) {
        // Le document vient de l'extérieur : Ghostscript tourne sous le compte limité LocalService.
        HANDLE tok = nullptr;
        ok = LogonUserW(L"LocalService", L"NT AUTHORITY", nullptr, LOGON32_LOGON_SERVICE, LOGON32_PROVIDER_DEFAULT, &tok)
            && CreateProcessAsUserW(tok, nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi);
        e = GetLastError(); if (tok) CloseHandle(tok);
    } else { ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, dir.c_str(), &si, &pi); e = GetLastError(); }
    CloseHandle(o); CloseHandle(nul);
    if (!ok) throw winErr("lancement de Ghostscript impossible", e);
    auto t0 = Clock::now(); DWORD code = 1; bool killed = false;
    while (WaitForSingleObject(pi.hProcess, 500) == WAIT_TIMEOUT)
        if (g_stop || Clock::now() - t0 > 15min) { TerminateProcess(pi.hProcess, 1); WaitForSingleObject(pi.hProcess, 5000); killed = true; break; }
    GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    std::ifstream f(err); std::string line;
    for (int i = 0; i < 15 && std::getline(f, line); i++) logf("Ghostscript : %s", line.c_str());
    if (killed) throw std::runtime_error("conversion du document interrompue");
    if (code) throw std::runtime_error("Ghostscript n'a pas pu convertir le document (code " + std::to_string(code) + ")");
}

static bool loadPbm(const fs::path& f, std::vector<char>& out) {
    std::ifstream s(f, std::ios::binary);
    if (!s) return false;
    std::string m; int w = 0, h = 0;
    s >> m >> std::ws;
    for (std::string skip; s.peek() == '#'; s >> std::ws) std::getline(s, skip);
    s >> w >> h; s.get();
    if (!s || m != "P4" || w <= 0 || h <= 0 || w > 20000 || h > 20000) throw std::runtime_error("image de page illisible");
    const size_t line = W / 8, sl = (w + 7) / 8;
    std::vector<char> row(sl);
    out.assign(line * H, 0);
    for (int y = 0; y < std::min(h, H); y++) {
        if (!s.read(row.data(), (std::streamsize)sl)) throw std::runtime_error("image de page tronquée");
        if (w % 8) row[sl - 1] &= (char)(0xFF << (8 - w % 8));
        std::memcpy(&out[(size_t)y * line], row.data(), std::min(line, sl));
    }
    return true;
}

// Retire l'habillage PJL éventuel autour du PostScript. false = ce n'est pas un document PostScript.
static bool cleanPs(const fs::path& in, const fs::path& out) {
    std::ifstream i(in, std::ios::binary);
    std::string head(65536, 0);
    i.read(head.data(), (std::streamsize)head.size()); head.resize((size_t)i.gcount());
    size_t p = head.find("%!");
    if (p == std::string::npos) return false;
    i.clear(); i.seekg(0, std::ios::end); long long end = i.tellg();
    long long tail = std::max<long long>((long long)p, end - 1024);
    std::string t((size_t)(end - tail), 0); i.seekg(tail); i.read(t.data(), (std::streamsize)t.size());
    if (size_t u = t.find("\x1b%-12345X"); u != std::string::npos) end = tail + (long long)u;
    i.clear(); i.seekg((long long)p);
    std::ofstream o(out, std::ios::binary);
    std::vector<char> b(1 << 16);
    for (long long left = end - (long long)p; left > 0;) {
        i.read(b.data(), std::min<long long>(left, (long long)b.size()));
        if (!i.gcount()) break;
        o.write(b.data(), i.gcount()); left -= i.gcount();
    }
    return o.good();
}

static void printFile(const fs::path& in, const fs::path& dir, bool rasterOnly) {
    fs::create_directories(dir);
    if (!cleanPs(in, dir / L"doc.ps")) throw std::runtime_error("format non reconnu (PostScript attendu)");
    rasterize(dir / L"doc.ps", dir);
    if (!fs::exists(pagePath(dir, 0))) { logf("Document vide, rien à imprimer"); return; }
    if (rasterOnly) return;
    printPages([&](unsigned n, std::vector<char>& raw) {
        if (!loadPbm(pagePath(dir, n), raw)) return false;
        std::error_code ec; fs::remove(pagePath(dir, n), ec); return true;
    });
}

// ---------- Serveur ----------
static std::mutex g_mx; static std::condition_variable g_cv; static std::deque<fs::path> g_queue;
static SOCKET g_listen = INVALID_SOCKET;

static void worker() {
    while (true) {
        fs::path job;
        { std::unique_lock l(g_mx); g_cv.wait(l, [] { return g_stop || !g_queue.empty(); }); if (g_stop) return; job = g_queue.front(); g_queue.pop_front(); }
        fs::path dir = job; dir.replace_extension(L"tmp");
        try { printFile(job, dir, false); }
        catch (std::exception& e) { if (g_stop) logf("Interrompu : %s", e.what()); else notify(std::string("Impression impossible : ") + e.what()); }
        std::error_code ec; fs::remove_all(dir, ec); fs::remove(job, ec);
    }
}
static void receive(SOCKET c, unsigned id) {
    DWORD to = 120000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char*)&to, sizeof to);
    fs::path f = g_spool / (L"doc-" + std::to_wstring(id) + L".job");
    unsigned long long total = 0; int n; bool ok = true;
    { std::ofstream o(f, std::ios::binary); std::vector<char> b(1 << 16);
      while ((n = recv(c, b.data(), (int)b.size(), 0)) > 0) { total += n; if (total > MAX_JOB || !o.write(b.data(), n)) { ok = false; break; } }
      if (n < 0) ok = false; }
    closesocket(c);
    std::error_code ec;
    if (!total || g_stop) { fs::remove(f, ec); return; }
    if (!ok) { fs::remove(f, ec); notify("Document reçu incomplet ou trop gros, il n'a pas été imprimé."); return; }
    logf("Document %u reçu (%llu octets)", id, total);
    { std::lock_guard l(g_mx); g_queue.push_back(f); } g_cv.notify_one();
}
static int serve() {
    std::error_code ec;
    fs::create_directories(g_spool, ec);
    for (auto& e : fs::directory_iterator(g_spool, ec)) { std::error_code e2; fs::remove_all(e.path(), e2); } // restes d'un arrêt brutal
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    BOOL ex = TRUE; setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&ex, sizeof ex);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(9100); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // localhost uniquement
    if (bind(g_listen, (sockaddr*)&a, sizeof a) || listen(g_listen, SOMAXCONN)) { logf("ERREUR : port 9100 indisponible (erreur %d)", WSAGetLastError()); return 1; }
    logf("Service prêt sur 127.0.0.1:9100");
    std::thread w(worker);
    for (unsigned id = 1; !g_stop; id++) {
        SOCKET c = accept(g_listen, nullptr, nullptr);
        if (c == INVALID_SOCKET) { if (g_stop) break; Sleep(200); continue; }
        receive(c, id); // le spouleur Windows envoie un document à la fois
    }
    g_cv.notify_all(); w.join();
    logf("Service arrêté");
    return 0;
}
static void requestStop() { { std::lock_guard l(g_mx); g_stop = true; } g_cv.notify_all(); if (g_listen != INVALID_SOCKET) closesocket(g_listen); }

static SERVICE_STATUS_HANDLE g_ssh;
static void report(DWORD st, DWORD code = 0) {
    SERVICE_STATUS s{}; s.dwServiceType = SERVICE_WIN32_OWN_PROCESS; s.dwCurrentState = st;
    s.dwControlsAccepted = st == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN : 0;
    s.dwWin32ExitCode = code; s.dwWaitHint = st == SERVICE_STOP_PENDING ? 30000 : 0; SetServiceStatus(g_ssh, &s);
}
static DWORD WINAPI onSvc(DWORD c, DWORD, void*, void*) {
    if (c == SERVICE_CONTROL_STOP || c == SERVICE_CONTROL_SHUTDOWN) { report(SERVICE_STOP_PENDING); requestStop(); }
    return NO_ERROR;
}
static void WINAPI svcMain(DWORD, wchar_t**) {
    g_ssh = RegisterServiceCtrlHandlerExW(SVC, onSvc, nullptr);
    report(SERVICE_RUNNING);
    int rc = 1;
    try { rc = serve(); } catch (std::exception& e) { logf("ERREUR : %s", e.what()); }
    report(SERVICE_STOPPED, rc ? ERROR_SERVICE_SPECIFIC_ERROR : 0);
}

int wmain(int argc, wchar_t** argv) {
    std::setbuf(stdout, nullptr); SetConsoleOutputCP(CP_UTF8);
    std::wstring cmd = argc > 1 ? argv[1] : L"";
    if (cmd == L"service") {
        wchar_t pd[MAX_PATH]; GetEnvironmentVariableW(L"ProgramData", pd, MAX_PATH);
        g_service = true; g_data = fs::path(pd) / L"LBP1120"; g_spool = g_data / L"spool";
        std::error_code ec; fs::create_directories(g_data, ec);
        SERVICE_TABLE_ENTRYW t[] = {{const_cast<wchar_t*>(SVC), svcMain}, {nullptr, nullptr}};
        return StartServiceCtrlDispatcherW(t) ? 0 : 1;
    }
    SetConsoleCtrlHandler(onCtrl, TRUE);
    try {
        if (cmd == L"etat") {
            Usb usb; if (!findPrinter(usb)) { logf("LBP-1120 introuvable (éteinte ou débranchée ?)"); return 2; }
            char junk[1024]; while (usb.read(junk, sizeof junk, 200)) {}
            UsbBuf buf(usb); std::iostream io(&buf); io.exceptions(std::ios::badbit | std::ios::failbit | std::ios::eofbit);
            Printer pr(io); dump(pr.GetStatus()); return 0;
        }
        if (cmd == L"test") { printPages([](unsigned n, std::vector<char>& r) { if (n) return false; r = testPage(); return true; }); return 0; }
        if (cmd == L"imprimer" && argc > 3) { printFile(argv[2], argv[3], false); return 0; }
        if (cmd == L"convertir" && argc > 3) { printFile(argv[2], argv[3], true); return 0; }
        if (cmd == L"decoder" && argc > 2) { std::vector<char> v; bool ok = loadPbm(argv[2], v); logf("%d %zu", ok, v.size()); return !ok; }
    } catch (std::exception& e) { logf("ERREUR : %s", e.what()); return 4; }
    logf("Usage :\n  lbp1120 etat                      lit l'état, n'imprime rien\n  lbp1120 test                      imprime une page de test\n  lbp1120 convertir doc.ps dossier  convertit sans imprimer\n  lbp1120 imprimer doc.ps dossier   imprime un fichier PostScript");
    return 1;
}
