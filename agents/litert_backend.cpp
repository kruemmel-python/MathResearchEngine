#include "litert_backend.hpp"
#include "software_json.hpp"

#include <limits>

#ifdef _WIN32
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

namespace mre::axioma {

std::string jsonEscape(const std::string& value) {
    std::ostringstream out;
    for (const unsigned char ch : value) {
        switch (ch) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default:
                if (ch < 0x20) {
                    out << "\\u" << std::hex << std::setw(4) << std::setfill('0')
                        << static_cast<unsigned>(ch) << std::dec << std::setfill(' ');
                } else {
                    out << static_cast<char>(ch);
                }
        }
    }
    return out.str();
}

LiteRtBackend::LiteRtBackend(std::string endpoint) : endpoint_(std::move(endpoint)) {
    while (!endpoint_.empty() && endpoint_.back() == '/') endpoint_.pop_back();
    constexpr std::string_view mock_prefix = "mockfile://";
    if (endpoint_.rfind(mock_prefix, 0) == 0) {
        const fs::path script_path = endpoint_.substr(mock_prefix.size());
        std::ifstream input(script_path, std::ios::binary);
        check(static_cast<bool>(input), "Cannot open LiteRT mock script: " + utf8(script_path));
        const std::string script((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        const auto root = software_json::parse(script);
        check(root.kind == software_json::Value::Kind::array_value,
              "LiteRT mock script must be a JSON array");
        for (const auto& item : root.array) {
            LiteRtResponse response;
            response.ok = !item.object.count("ok") || item.at("ok").text == "true";
            if (item.object.count("text")) response.text = item.at("text").str();
            response.backend = item.object.count("backend") ? item.at("backend").str() : "deterministic-regression";
            response.error = item.object.count("error") ? item.at("error").str() : "";
            scripted_responses_.push_back(std::move(response));
        }
    }
}

#ifdef _WIN32
namespace {

std::wstring toWide(const std::string& text) {
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                            static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) throw std::runtime_error("LiteRT endpoint is not valid UTF-8");
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        wide.data(), needed);
    return wide;
}

std::string toUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                            static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) throw std::runtime_error("LiteRT endpoint contains invalid characters");
    std::string utf8(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        utf8.data(), needed, nullptr, nullptr);
    return utf8;
}

struct WinHandle {
    HINTERNET handle = nullptr;
    ~WinHandle() { if (handle) WinHttpCloseHandle(handle); }
    WinHandle(const WinHandle&) = delete;
    WinHandle() = default;
};

std::string winHttpPost(const std::string& endpoint, const std::string& body, uint32_t timeout_ms) {
    const std::wstring url = toWide(endpoint + "/v1/omni/analyze");
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = static_cast<DWORD>(-1);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts)) {
        throw std::runtime_error("Cannot parse LiteRT endpoint");
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/v1/omni/analyze";

    WinHandle session; session.handle = WinHttpOpen(L"MRE-AXIOMA/0.1", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.handle) throw std::runtime_error("Cannot initialise local LiteRT HTTP client");
    const int timeout = timeout_ms > static_cast<uint32_t>(std::numeric_limits<int>::max())
                            ? std::numeric_limits<int>::max() : static_cast<int>(timeout_ms);
    WinHttpSetTimeouts(session.handle, timeout, timeout, timeout, timeout);
    WinHandle connection; connection.handle = WinHttpConnect(session.handle, host.c_str(), parts.nPort, 0);
    if (!connection.handle) throw std::runtime_error("Cannot connect to local LiteRT service");
    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    WinHandle request; request.handle = WinHttpOpenRequest(connection.handle, L"POST", path.c_str(), nullptr,
                                                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request.handle) throw std::runtime_error("Cannot create LiteRT HTTP request");
    const wchar_t* headers = L"Content-Type: application/json\r\n";
    if (!WinHttpSendRequest(request.handle, headers, static_cast<DWORD>(-1L),
                            const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                            static_cast<DWORD>(body.size()), 0) || !WinHttpReceiveResponse(request.handle, nullptr)) {
        throw std::runtime_error("Local LiteRT request failed");
    }
    DWORD status = 0, status_len = sizeof(status);
    if (!WinHttpQueryHeaders(request.handle, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_len, WINHTTP_NO_HEADER_INDEX) ||
        status < 200 || status >= 300) {
        throw std::runtime_error("Local LiteRT service returned HTTP " + std::to_string(status));
    }
    std::string response;
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.handle, &available)) throw std::runtime_error("Cannot read LiteRT response");
        if (!available) break;
        const size_t start = response.size();
        response.resize(start + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.handle, response.data() + start, available, &read)) {
            throw std::runtime_error("Cannot read LiteRT response body");
        }
        response.resize(start + read);
    }
    return response;
}
} // namespace
#endif

LiteRtResponse LiteRtBackend::infer(const LiteRtRequest& request) const {
    LiteRtResponse result;
    if (request.system_prompt.empty() || request.user_prompt.empty()) {
        result.error = "LiteRT request requires a system prompt and a user prompt";
        return result;
    }
    if (request.max_output_tokens < 1 || request.max_output_tokens > 4096) {
        result.error = "LiteRT max_output_tokens must be 1..4096";
        return result;
    }
    if (endpoint_.rfind("mockfile://", 0) == 0) {
        if (next_scripted_response_ >= scripted_responses_.size()) {
            result.error = "LiteRT mock script has no response for this normal coordinator request";
            return result;
        }
        result = scripted_responses_[next_scripted_response_++];
        return result;
    }
    const std::string body = "{\"system\":\"" + jsonEscape(request.system_prompt) +
                             "\",\"prompt\":\"" + jsonEscape(request.user_prompt) +
                             "\",\"max_output_tokens\":" + std::to_string(request.max_output_tokens) + "}";
    try {
#ifdef _WIN32
        const std::string raw = winHttpPost(endpoint_, body, timeout_ms_);
        const auto root = software_json::parse(raw);
        result.ok = root.at("ok").text == "true";
        if (root.object.count("text")) result.text = root.at("text").str();
        if (root.object.count("backend")) result.backend = root.at("backend").str();
        if (root.object.count("elapsed_sec")) result.elapsed_ms = static_cast<uint32_t>(std::stod(root.at("elapsed_sec").text) * 1000.0);
        if (!result.ok && root.object.count("error")) result.error = root.at("error").str();
        if (!result.ok && result.error.empty()) result.error = "LiteRT returned an unsuccessful response";
#else
        (void)body;
        result.error = "The built-in LiteRT client is currently supported on Windows only";
#endif
    } catch (const std::exception& error) {
        result.error = error.what();
    }
    return result;
}

} // namespace mre::axioma
