#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

namespace fs = std::filesystem;
namespace {

constexpr UINT WM_AXIOMA_LOG = WM_APP + 41;
constexpr UINT WM_AXIOMA_DONE = WM_APP + 42;
constexpr int ID_RUN = 1001;
constexpr int ID_OPEN = 1002;
constexpr int ID_AGENTS = 1003;
constexpr int ID_TOKENS = 1004;
constexpr int ID_EXPORT_HTML = 1005;
constexpr int ID_SOURCE_LEAN = 1006;

HWND windowHandle{};
HWND topicBox{};
HWND agentsBox{};
HWND tokensBox{};
HWND logBox{};
HWND statusBox{};
HWND runButton{};
HWND openButton{};
HWND exportHtmlButton{};
HWND sourceLeanCheck{};
fs::path projectRoot;
std::atomic<bool> running{false};

fs::path defaultMathReSource() {
    wchar_t configured[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"MRE_AXIOMA_SOURCE_DATABASE", configured, MAX_PATH) > 0) return configured;
    return projectRoot / L"data" / L"math_re" / L"research.sqlite";
}

std::wstring quote(const std::wstring& value) {
    std::wstring result = L"\"";
    for (const wchar_t ch : value) {
        if (ch == L'\"') result += L'\\';
        result += ch;
    }
    return result + L"\"";
}

std::wstring text(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring value(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(control, value.data(), length + 1);
    value.resize(static_cast<size_t>(length));
    return value;
}

void appendLog(const std::wstring& value) {
    auto* copied = new std::wstring(value);
    PostMessageW(windowHandle, WM_AXIOMA_LOG, 0, reinterpret_cast<LPARAM>(copied));
}

void appendUtf8(const std::string& value) {
    if (value.empty()) return;
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size > 0) {
        std::wstring converted(static_cast<size_t>(size), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), converted.data(), size);
        appendLog(converted + L"\r\n");
    } else {
        appendLog(std::wstring(value.begin(), value.end()) + L"\r\n");
    }
}

std::wstring latestOutcomeStatus() {
    const fs::path runs = projectRoot / L"axioma_runs";
    fs::path latest;
    fs::file_time_type latest_time{};
    if (!fs::is_directory(runs)) return L"Lauf abgeschlossen; kein Teamabschluss gefunden.";
    for (const auto& entry : fs::directory_iterator(runs)) {
        if (!entry.is_directory()) continue;
        const fs::path report = entry.path() / L"team_outcome.json";
        if (!fs::is_regular_file(report)) continue;
        const auto modified = fs::last_write_time(report);
        if (latest.empty() || modified > latest_time) { latest = report; latest_time = modified; }
    }
    if (latest.empty()) return L"Lauf abgeschlossen; kein Teamabschluss gefunden.";
    std::ifstream input(latest, std::ios::binary);
    const std::string json{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    // The source-guided Lean formalizer is intentionally resource-scheduled:
    // do not make a normal GUI run look like a proof failure when the deep
    // import closure was deliberately deferred to protect the machine.
    const fs::path manifest = latest.parent_path() / L"manifest.json";
    if (fs::is_regular_file(manifest)) {
        std::ifstream manifestInput(manifest, std::ios::binary);
        const std::string manifestJson{std::istreambuf_iterator<char>(manifestInput), std::istreambuf_iterator<char>()};
        if (manifestJson.find("\"math_re_source_formalizer_mode\": \"deferred_resource_budget\"") != std::string::npos &&
            json.find("FORMALLY_PROVEN") == std::string::npos) {
            return L"Quellengebundene Math_re-Aufgaben erstellt; Lean-Formalisierung ist wegen Ressourcenbudget geplant, noch nicht ausgeführt.";
        }
    }
    if (json.find("USER_SUPPLIED_BASELINE_FORMALLY_PROVEN") != std::string::npos)
        return L"Vorgegebene Formel durch Team und Lean bestätigt – keine neue Entdeckung.";
    if (json.find("LOCAL_BASELINE_FORMALLY_PROVEN") != std::string::npos)
        return L"Bekannte Baseline durch Team und Lean bestätigt – keine neue Entdeckung.";
    if (json.find("_CANDIDATE_FORMALLY_PROVEN") != std::string::npos)
        return L"Teamkandidat von Lean formal bestätigt.";
    if (json.find("LOCAL_BASELINE_CONFIRMED_NUMERIC") != std::string::npos)
        return L"Bekannte Baseline gemeinsam numerisch bestätigt – kein Lean-Beweis.";
    if (json.find("USER_SUPPLIED_BASELINE_CONFIRMED_NUMERIC") != std::string::npos)
        return L"Vorgegebene Formel gemeinsam numerisch bestätigt – keine neue Entdeckung und kein Lean-Beweis.";
    if (json.find("_CANDIDATE_NUMERIC") != std::string::npos)
        return L"Teamkandidat numerisch bestätigt – noch kein Lean-Beweis.";
    if (json.find("_CANDIDATE_UNVERIFIED") != std::string::npos)
        return L"Kandidat vorgeschlagen, aber ohne ausreichenden Teamkonsens.";
    if (json.find("_BASELINE_ANALYSIS") != std::string::npos)
        return L"Thema analysiert; kein neuer belastbarer Kandidat.";
    return L"Lauf abgeschlossen; Details und Verifikationsbericht liegen in axioma_runs.";
}

bool runProcess(const std::wstring& executable, const std::wstring& arguments) {
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), nullptr, TRUE};
    HANDLE readPipe = nullptr;
    HANDLE writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &attributes, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdOutput = writePipe;
    startup.hStdError = writePipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process{};
    std::wstring command = quote(executable) + L" " + arguments;
    const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, projectRoot.c_str(), &startup, &process);
    CloseHandle(writePipe);
    if (!started) {
        CloseHandle(readPipe);
        appendLog(L"Prozessstart fehlgeschlagen: " + std::to_wstring(GetLastError()) + L"\r\n");
        return false;
    }
    char buffer[4096];
    DWORD read = 0;
    std::string pending;
    while (ReadFile(readPipe, buffer, sizeof(buffer), &read, nullptr) && read) {
        pending.append(buffer, read);
        size_t newline = 0;
        while ((newline = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            appendUtf8(line);
        }
    }
    if (!pending.empty()) appendUtf8(pending);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(readPipe);
    appendLog(L"[AXIOMA Prozess beendet: Code " + std::to_wstring(exitCode) + L"]\r\n");
    return exitCode == 0;
}

void beginRun() {
    if (running.exchange(true)) return;
    const std::wstring topic = text(topicBox);
    if (topic.empty()) {
        MessageBoxW(windowHandle, L"Bitte ein Forschungsthema eingeben.", L"MRE AXIOMA", MB_ICONWARNING);
        running = false;
        return;
    }
    const int selection = static_cast<int>(SendMessageW(agentsBox, CB_GETCURSEL, 0, 0));
    const int agents = selection == 0 ? 1 : selection == 1 ? 2 : 4;
    const std::wstring tokenText = text(tokensBox);
    unsigned long tokens = 0;
    try { tokens = std::stoul(tokenText); } catch (...) { tokens = 0; }
    if (tokens < 128 || tokens > 4096) {
        MessageBoxW(windowHandle, L"Token-Budget muss zwischen 128 und 4096 liegen.", L"MRE AXIOMA", MB_ICONWARNING);
        running = false;
        return;
    }
    EnableWindow(runButton, FALSE);
    SetWindowTextW(statusBox, L"AXIOMA-Forschungsrunde läuft lokal …");
    const fs::path sourceDatabase = defaultMathReSource();
    const bool sourceAvailable = fs::is_regular_file(sourceDatabase);
    appendLog(L"[AXIOMA] Lokaler Lauf mit " + std::to_wstring(agents) + L" Rolle(n) gestartet.\r\n");
    appendLog(sourceAvailable ? L"[AXIOMA] Math_re-Quelldatenbank wird schreibgeschützt eingebunden.\r\n"
                              : L"[AXIOMA] WARNUNG: Die lokale Math_re-Quelldatenbank fehlt; der Lauf wird nicht als quellgebundenes Ergebnis gewertet.\r\n");
    const bool scheduleSourceLean = SendMessageW(sourceLeanCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (scheduleSourceLean) appendLog(L"[AXIOMA] Quellen-Lean-Formalisierung ist bewusst aktiviert; tiefe Math_re-Imports können mehrere GiB benötigen.\r\n");
    std::thread([topic, agents, tokens, sourceAvailable, sourceDatabase, scheduleSourceLean] {
        const fs::path script = projectRoot / L"RUN_AXIOMA_RESEARCH.ps1";
        std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File " + quote(script.wstring()) +
                                  L" -Topic " + quote(topic) + L" -AgentCount " + std::to_wstring(agents) +
                                  L" -MaxOutputTokens " + std::to_wstring(tokens);
        if (sourceAvailable) args += L" -SourceDatabase " + quote(sourceDatabase.wstring());
        if (scheduleSourceLean) args += L" -AutoFormalizer";
        const bool ok = runProcess(L"powershell.exe", args);
        PostMessageW(windowHandle, WM_AXIOMA_DONE, ok ? 1 : 0, 0);
    }).detach();
}

fs::path latestRunDirectory() {
    const fs::path runs = projectRoot / L"axioma_runs";
    fs::path latest;
    fs::file_time_type latest_time{};
    if (!fs::is_directory(runs)) return {};
    for (const auto& entry : fs::directory_iterator(runs)) {
        if (!entry.is_directory()) continue;
        const fs::path manifest = entry.path() / L"manifest.json";
        if (!fs::is_regular_file(manifest)) continue;
        const auto modified = fs::last_write_time(manifest);
        if (latest.empty() || modified > latest_time) { latest = entry.path(); latest_time = modified; }
    }
    return latest;
}

void beginHtmlExport() {
    if (running.exchange(true)) return;
    const fs::path run = latestRunDirectory();
    if (run.empty()) {
        MessageBoxW(windowHandle, L"Es ist noch kein AXIOMA-Lauf für den HTML-Export vorhanden.", L"MRE AXIOMA", MB_ICONWARNING);
        running = false;
        return;
    }
    EnableWindow(runButton, FALSE);
    EnableWindow(exportHtmlButton, FALSE);
    SetWindowTextW(statusBox, L"Lokale LLM-Auswertung und HTML-Bericht werden erstellt …");
    appendLog(L"[AXIOMA] Erstelle LLM-Auswertung für: " + run.wstring() + L"\r\n");
    std::thread([run] {
        const fs::path script = projectRoot / L"EXPORT_AXIOMA_HTML.ps1";
        const std::wstring args = L"-NoProfile -ExecutionPolicy Bypass -File " + quote(script.wstring()) +
            L" -RunDirectory " + quote(run.wstring());
        const bool ok = runProcess(L"powershell.exe", args);
        PostMessageW(windowHandle, WM_AXIOMA_DONE, ok ? 2 : 0, 0);
    }).detach();
}

void openRuns() {
    const fs::path runs = projectRoot / L"axioma_runs";
    fs::create_directories(runs);
    ShellExecuteW(windowHandle, L"open", L"explorer.exe", quote(runs.wstring()).c_str(), nullptr, SW_SHOWNORMAL);
}

void layout(HWND window) {
    RECT rect{};
    GetClientRect(window, &rect);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    MoveWindow(topicBox, 18, 63, width - 36, 82, TRUE);
    MoveWindow(agentsBox, 105, 162, 90, 120, TRUE);
    MoveWindow(tokensBox, 352, 162, 92, 26, TRUE);
    MoveWindow(runButton, 18, 204, 190, 32, TRUE);
    MoveWindow(openButton, 218, 204, 190, 32, TRUE);
    MoveWindow(exportHtmlButton, 418, 204, 190, 32, TRUE);
    MoveWindow(sourceLeanCheck, 618, 204, (std::max)(160, width - 636), 32, TRUE);
    MoveWindow(statusBox, 18, 246, width - 36, 22, TRUE);
    MoveWindow(logBox, 18, 275, width - 36, (std::max)(100, height - 293), TRUE);
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            CreateWindowW(L"STATIC", L"MRE – AXIOMA | Autonomous Multi-Agent Mathematical Discovery", WS_CHILD | WS_VISIBLE,
                          18, 14, 700, 26, window, nullptr, nullptr, nullptr);
            CreateWindowW(L"STATIC", L"Forschungsthema:", WS_CHILD | WS_VISIBLE, 18, 43, 160, 18, window, nullptr, nullptr, nullptr);
            topicBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL,
                                        18, 63, 1, 1, window, nullptr, nullptr, nullptr);
            CreateWindowW(L"STATIC", L"Agenten:", WS_CHILD | WS_VISIBLE, 18, 166, 80, 18, window, nullptr, nullptr, nullptr);
            agentsBox = CreateWindowW(L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                      105, 162, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_AGENTS)), nullptr, nullptr);
            SendMessageW(agentsBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"1 – EXPLORATOR"));
            SendMessageW(agentsBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"2 – EXPLORATOR + ANALYTICUS"));
            SendMessageW(agentsBox, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"4 – vollständiges Forschungsteam"));
            SendMessageW(agentsBox, CB_SETCURSEL, 2, 0);
            CreateWindowW(L"STATIC", L"Token-Budget:", WS_CHILD | WS_VISIBLE, 242, 166, 104, 18, window, nullptr, nullptr, nullptr);
            tokensBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"768", WS_CHILD | WS_VISIBLE | ES_NUMBER,
                                         352, 162, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_TOKENS)), nullptr, nullptr);
            runButton = CreateWindowW(L"BUTTON", L"Forschung starten", WS_CHILD | WS_VISIBLE,
                                      18, 204, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_RUN)), nullptr, nullptr);
            openButton = CreateWindowW(L"BUTTON", L"Laufartefakte öffnen", WS_CHILD | WS_VISIBLE,
                                       232, 204, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_OPEN)), nullptr, nullptr);
            exportHtmlButton = CreateWindowW(L"BUTTON", L"HTML exportieren", WS_CHILD | WS_VISIBLE,
                                             418, 204, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_EXPORT_HTML)), nullptr, nullptr);
            sourceLeanCheck = CreateWindowW(L"BUTTON", L"Quellen-Lean (RAM)", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                             618, 204, 1, 1, window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SOURCE_LEAN)), nullptr, nullptr);
            statusBox = CreateWindowW(L"STATIC", fs::is_regular_file(defaultMathReSource())
                                      ? L"Bereit. Lokale Math_re-Quelle wird schreibgeschützt eingebunden."
                                      : L"Bereit. Lokale Math_re-Quelle nicht verfügbar; Ergebnisse werden nicht als quellgebunden gewertet.", WS_CHILD | WS_VISIBLE,
                                      18, 246, 1, 1, window, nullptr, nullptr, nullptr);
            logBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
                                     18, 275, 1, 1, window, nullptr, nullptr, nullptr);
            return 0;
        case WM_SIZE:
            layout(window);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == ID_RUN) beginRun();
            if (LOWORD(wParam) == ID_OPEN) openRuns();
            if (LOWORD(wParam) == ID_EXPORT_HTML) beginHtmlExport();
            return 0;
        case WM_AXIOMA_LOG: {
            std::unique_ptr<std::wstring> line(reinterpret_cast<std::wstring*>(lParam));
            const int length = GetWindowTextLengthW(logBox);
            SendMessageW(logBox, EM_SETSEL, length, length);
            SendMessageW(logBox, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(line->c_str()));
            return 0;
        }
        case WM_AXIOMA_DONE:
            running = false;
            EnableWindow(runButton, TRUE);
            EnableWindow(exportHtmlButton, TRUE);
            SetWindowTextW(statusBox, wParam == 2 ? L"HTML-Bericht erstellt und im Standardbrowser geöffnet." : (wParam ? latestOutcomeStatus().c_str() :
                                               L"Lauf beendet; bitte das Log und die Rohartefakte prüfen."));
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(window, message, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    wchar_t modulePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    projectRoot = fs::path(modulePath).parent_path();
    for (int level = 0; level < 5 && !fs::exists(projectRoot / L"RUN_AXIOMA_RESEARCH.ps1"); ++level) projectRoot = projectRoot.parent_path();
    if (!fs::exists(projectRoot / L"RUN_AXIOMA_RESEARCH.ps1")) {
        MessageBoxW(nullptr, L"MRE-AXIOMA-Projektwurzel wurde nicht gefunden.", L"MRE AXIOMA", MB_ICONERROR);
        return 2;
    }
    WNDCLASSW windowClass{};
    windowClass.hInstance = instance;
    windowClass.lpfnWndProc = windowProc;
    windowClass.lpszClassName = L"MRE_AxiomaIde";
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&windowClass);
    windowHandle = CreateWindowW(windowClass.lpszClassName, L"MRE AXIOMA | Autonomous Research Laboratory",
                                 WS_OVERLAPPEDWINDOW | WS_VISIBLE, CW_USEDEFAULT, CW_USEDEFAULT, 830, 650,
                                 nullptr, nullptr, instance, nullptr);
    if (!windowHandle) return 1;
    ShowWindow(windowHandle, show);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
