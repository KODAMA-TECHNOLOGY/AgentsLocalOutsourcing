// dsh_desktop_import.cpp — Standalone single-file converter that discovers a
// DeepSeek Desktop configuration from the configured DeepSeek Harness directory
// (or user DSH_HOME), strips Electron UI-only bundles/entries, converts it into
// a headless-capable DeepSeek Harness CLI profile, and validates it with `dsh`.
//
// Build (MinGW-w64):
//   g++ -std=c++20 -O2 -static -municode -static-libgcc -static-libstdc++ ^
//       dsh_desktop_import.cpp -o dsh-desktop-import.exe

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace dsh_import {

// ---------------------------------------------------------------------------
// String and UTF-8 / UTF-16 helpers
// ---------------------------------------------------------------------------

static std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return L"";
    int needed = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed);
    return out;
}

static std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return "";
    int needed = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return "";
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

static std::string PathToUtf8(const fs::path& p) {
    return WideToUtf8(p.wstring());
}

static std::string Trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) ++start;
    size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) --end;
    return s.substr(start, end - start);
}

static std::string ToLowerAscii(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

static bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

static bool EndsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static std::string GetEnvUtf8(const wchar_t* name) {
    DWORD needed = GetEnvironmentVariableW(name, nullptr, 0);
    if (needed == 0) return "";
    std::wstring buf(needed, L'\0');
    DWORD written = GetEnvironmentVariableW(name, buf.data(), needed);
    if (written == 0) return "";
    buf.resize(written);
    return WideToUtf8(buf);
}

static fs::path ExePath() {
    std::wstring buf(32768, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(len);
    return fs::path(buf);
}

static bool ReadFileUtf8(const fs::path& path, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    out = ss.str();
    if (out.size() >= 3 && static_cast<unsigned char>(out[0]) == 0xEF &&
        static_cast<unsigned char>(out[1]) == 0xBB && static_cast<unsigned char>(out[2]) == 0xBF) {
        out.erase(0, 3);
    }
    return true;
}

static bool WriteFileUtf8(const fs::path& path, const std::string& content) {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

static std::string TimestampTag() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u%02u%02u-%02u%02u%02u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(buf);
}

// ---------------------------------------------------------------------------
// Minimal self-contained JSON value / parser / serializer
// ---------------------------------------------------------------------------

struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string str;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    static Json Null() { return Json{}; }
    static Json Bool(bool v) { Json j; j.type = Type::Bool; j.boolean = v; return j; }
    static Json Number(double v) { Json j; j.type = Type::Number; j.number = v; return j; }
    static Json String(std::string v) { Json j; j.type = Type::String; j.str = std::move(v); return j; }
    static Json Array() { Json j; j.type = Type::Array; return j; }
    static Json Object() { Json j; j.type = Type::Object; return j; }

    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
    bool IsString() const { return type == Type::String; }
    bool IsBool() const { return type == Type::Bool; }

    const Json* Find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& [k, v] : members) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    Json* FindMut(const std::string& key) {
        if (type != Type::Object) return nullptr;
        for (auto& [k, v] : members) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    Json& operator[](const std::string& key) {
        if (type != Type::Object) { type = Type::Object; members.clear(); }
        for (auto& [k, v] : members) {
            if (k == key) return v;
        }
        members.emplace_back(key, Json::Null());
        return members.back().second;
    }

    void Push(Json v) {
        if (type != Type::Array) { type = Type::Array; items.clear(); }
        items.push_back(std::move(v));
    }

    std::string AsString(const std::string& fallback = "") const {
        return type == Type::String ? str : fallback;
    }

    static std::string Escape(const std::string& s) {
        std::string out = "\"";
        for (unsigned char c : s) {
            switch (c) {
                case '"': out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\b': out += "\\b"; break;
                case '\f': out += "\\f"; break;
                case '\n': out += "\\n"; break;
                case '\r': out += "\\r"; break;
                case '\t': out += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out.push_back(static_cast<char>(c));
                    }
            }
        }
        out.push_back('"');
        return out;
    }

    std::string Dump(int indent = 2, int level = 0) const {
        switch (type) {
            case Type::Null: return "null";
            case Type::Bool: return boolean ? "true" : "false";
            case Type::Number: {
                std::ostringstream os;
                if (static_cast<double>(static_cast<long long>(number)) == number) {
                    os << static_cast<long long>(number);
                } else {
                    os << number;
                }
                return os.str();
            }
            case Type::String: return Escape(str);
            case Type::Array: {
                if (items.empty()) return "[]";
                std::string out = "[";
                for (size_t i = 0; i < items.size(); ++i) {
                    if (indent >= 0) out += "\n" + std::string(static_cast<size_t>((level + 1) * indent), ' ');
                    out += items[i].Dump(indent, level + 1);
                    if (i + 1 < items.size()) out += (indent >= 0 ? "," : ",");
                }
                if (indent >= 0) out += "\n" + std::string(static_cast<size_t>(level * indent), ' ');
                out += "]";
                return out;
            }
            case Type::Object: {
                if (members.empty()) return "{}";
                std::string out = "{";
                for (size_t i = 0; i < members.size(); ++i) {
                    if (indent >= 0) out += "\n" + std::string(static_cast<size_t>((level + 1) * indent), ' ');
                    out += Escape(members[i].first);
                    out += (indent >= 0 ? ": " : ":");
                    out += members[i].second.Dump(indent, level + 1);
                    if (i + 1 < members.size()) out += ",";
                }
                if (indent >= 0) out += "\n" + std::string(static_cast<size_t>(level * indent), ' ');
                out += "}";
                return out;
            }
        }
        return "null";
    }

    class Parser {
    public:
        explicit Parser(const std::string& src) : src_(src) {}
        bool Parse(Json& out, std::string& err) {
            SkipWs();
            if (!ParseValue(out, err)) return false;
            SkipWs();
            if (pos_ != src_.size()) {
                err = "unexpected trailing characters in JSON";
                return false;
            }
            return true;
        }
    private:
        const std::string& src_;
        size_t pos_ = 0;

        void SkipWs() {
            while (pos_ < src_.size() && (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
                ++pos_;
            }
        }

        static void AppendUtf8(uint32_t cp, std::string& dst) {
            if (cp <= 0x7F) {
                dst.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FF) {
                dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
                dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else if (cp <= 0xFFFF) {
                dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
                dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
                dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
                dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
        }

        bool ParseHex4(uint32_t& val) {
            if (pos_ + 4 > src_.size()) return false;
            val = 0;
            for (int i = 0; i < 4; ++i) {
                char c = src_[pos_++];
                val <<= 4;
                if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
                else return false;
            }
            return true;
        }

        bool ParseString(std::string& out, std::string& err) {
            if (pos_ >= src_.size() || src_[pos_] != '"') { err = "expected '\"'"; return false; }
            ++pos_;
            out.clear();
            while (pos_ < src_.size()) {
                char c = src_[pos_++];
                if (c == '"') return true;
                if (c == '\\') {
                    if (pos_ >= src_.size()) { err = "unterminated escape"; return false; }
                    char e = src_[pos_++];
                    switch (e) {
                        case '"': out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/': out.push_back('/'); break;
                        case 'b': out.push_back('\b'); break;
                        case 'f': out.push_back('\f'); break;
                        case 'n': out.push_back('\n'); break;
                        case 'r': out.push_back('\r'); break;
                        case 't': out.push_back('\t'); break;
                        case 'u': {
                            uint32_t cp = 0;
                            if (!ParseHex4(cp)) { err = "invalid \\u escape"; return false; }
                            if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                                size_t saved = pos_;
                                pos_ += 2;
                                uint32_t low = 0;
                                if (ParseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                } else {
                                    pos_ = saved;
                                }
                            }
                            AppendUtf8(cp, out);
                            break;
                        }
                        default: err = "unknown escape sequence"; return false;
                    }
                } else {
                    out.push_back(c);
                }
            }
            err = "unterminated string";
            return false;
        }

        bool ParseValue(Json& out, std::string& err) {
            SkipWs();
            if (pos_ >= src_.size()) { err = "unexpected end of JSON"; return false; }
            char c = src_[pos_];
            if (c == '"') {
                std::string s;
                if (!ParseString(s, err)) return false;
                out = Json::String(std::move(s));
                return true;
            }
            if (c == '{') {
                ++pos_;
                out = Json::Object();
                SkipWs();
                if (pos_ < src_.size() && src_[pos_] == '}') { ++pos_; return true; }
                while (true) {
                    SkipWs();
                    std::string key;
                    if (!ParseString(key, err)) return false;
                    SkipWs();
                    if (pos_ >= src_.size() || src_[pos_] != ':') { err = "expected ':'"; return false; }
                    ++pos_;
                    Json val;
                    if (!ParseValue(val, err)) return false;
                    out[key] = std::move(val);
                    SkipWs();
                    if (pos_ >= src_.size()) { err = "unterminated object"; return false; }
                    if (src_[pos_] == '}') { ++pos_; return true; }
                    if (src_[pos_] != ',') { err = "expected ',' or '}'"; return false; }
                    ++pos_;
                }
            }
            if (c == '[') {
                ++pos_;
                out = Json::Array();
                SkipWs();
                if (pos_ < src_.size() && src_[pos_] == ']') { ++pos_; return true; }
                while (true) {
                    Json val;
                    if (!ParseValue(val, err)) return false;
                    out.Push(std::move(val));
                    SkipWs();
                    if (pos_ >= src_.size()) { err = "unterminated array"; return false; }
                    if (src_[pos_] == ']') { ++pos_; return true; }
                    if (src_[pos_] != ',') { err = "expected ',' or ']'"; return false; }
                    ++pos_;
                }
            }
            if (src_.compare(pos_, 4, "true") == 0) { pos_ += 4; out = Json::Bool(true); return true; }
            if (src_.compare(pos_, 5, "false") == 0) { pos_ += 5; out = Json::Bool(false); return true; }
            if (src_.compare(pos_, 4, "null") == 0) { pos_ += 4; out = Json::Null(); return true; }
            if (c == '-' || (c >= '0' && c <= '9')) {
                size_t start = pos_;
                if (src_[pos_] == '-') ++pos_;
                while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
                if (pos_ < src_.size() && src_[pos_] == '.') {
                    ++pos_;
                    while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
                }
                if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
                    ++pos_;
                    if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
                    while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
                }
                out = Json{};
                out.type = Type::Number;
                out.number = std::strtod(src_.substr(start, pos_ - start).c_str(), nullptr);
                return true;
            }
            err = std::string("unexpected token at '") + src_[pos_] + "'";
            return false;
        }
    };

    static bool Parse(const std::string& src, Json& out, std::string& err) {
        Parser p(src);
        return p.Parse(out, err);
    }
};

// ---------------------------------------------------------------------------
// Process execution with optional UTF-16 environment override (DSH_HOME)
// ---------------------------------------------------------------------------

struct ProcessResult {
    int exit_code = -1;
    std::string stdout_text;
    std::string stderr_text;
    std::string launch_error;
};

static std::wstring QuoteArg(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"&|<>^%!") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (size_t i = 0; i < arg.size(); ++i) {
        size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') { ++backslashes; ++i; }
        if (i == arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

static std::vector<wchar_t> BuildUnicodeEnvironmentBlock(const std::map<std::wstring, std::wstring>& overrides) {
    std::vector<wchar_t> block;
    LPWCH raw = GetEnvironmentStringsW();
    if (raw) {
        std::set<std::wstring> overriddenKeys;
        for (const auto& [k, _] : overrides) {
            std::wstring lk = k;
            std::transform(lk.begin(), lk.end(), lk.begin(), ::towupper);
            overriddenKeys.insert(lk);
        }
        const wchar_t* cur = raw;
        while (*cur) {
            size_t len = wcslen(cur);
            std::wstring entry(cur, len);
            size_t eq = entry.find(L'=', 1);
            std::wstring keyUpper = (eq == std::wstring::npos) ? entry : entry.substr(0, eq);
            std::transform(keyUpper.begin(), keyUpper.end(), keyUpper.begin(), ::towupper);
            if (!overriddenKeys.count(keyUpper)) {
                block.insert(block.end(), entry.begin(), entry.end());
                block.push_back(L'\0');
            }
            cur += len + 1;
        }
        FreeEnvironmentStringsW(raw);
    }
    for (const auto& [k, v] : overrides) {
        std::wstring line = k + L"=" + v;
        block.insert(block.end(), line.begin(), line.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

static ProcessResult RunProcessCapture(const std::wstring& cmdLine, const fs::path& cwd,
                                       const std::map<std::wstring, std::wstring>& envOverrides) {
    ProcessResult result;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0) || !CreatePipe(&errRead, &errWrite, &sa, 0)) {
        if (outRead) CloseHandle(outRead);
        if (outWrite) CloseHandle(outWrite);
        if (errRead) CloseHandle(errRead);
        if (errWrite) CloseHandle(errWrite);
        result.launch_error = "CreatePipe failed";
        return result;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::vector<wchar_t> envBlock;
    void* envPtr = nullptr;
    DWORD flags = CREATE_NO_WINDOW;
    if (!envOverrides.empty()) {
        envBlock = BuildUnicodeEnvironmentBlock(envOverrides);
        envPtr = envBlock.data();
        flags |= CREATE_UNICODE_ENVIRONMENT;
    }

    std::wstring mutableCmd = cmdLine;
    std::wstring cwdW = cwd.empty() ? L"" : cwd.wstring();
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, mutableCmd.data(), nullptr, nullptr, TRUE, flags, envPtr,
                             cwdW.empty() ? nullptr : cwdW.c_str(), &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(errWrite);

    if (!ok) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        result.launch_error = "CreateProcessW failed (err " + std::to_string(GetLastError()) + ")";
        return result;
    }

    auto readAll = [](HANDLE h, std::string& dst) {
        char buf[4096];
        DWORD readBytes = 0;
        while (ReadFile(h, buf, sizeof(buf), &readBytes, nullptr) && readBytes > 0) {
            dst.append(buf, readBytes);
        }
    };
    readAll(outRead, result.stdout_text);
    readAll(errRead, result.stderr_text);
    CloseHandle(outRead);
    CloseHandle(errRead);

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    result.exit_code = static_cast<int>(exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return result;
}

static std::wstring BuildDshCommand(const fs::path& dshCli, const std::vector<std::string>& args) {
    std::wstring cmd = QuoteArg(dshCli.wstring());
    for (const auto& a : args) {
        cmd.push_back(L' ');
        cmd += QuoteArg(Utf8ToWide(a));
    }
    std::string ext = ToLowerAscii(PathToUtf8(dshCli.extension()));
    if (ext == ".cmd" || ext == ".bat") {
        cmd = L"cmd.exe /d /v:off /s /c \"" + cmd + L"\"";
    }
    return cmd;
}

// ---------------------------------------------------------------------------
// Harness and Desktop configuration discovery
// ---------------------------------------------------------------------------

struct Discovery {
    fs::path configPath;
    std::string configHarnessPath;
    std::string configHarnessProfile;
    fs::path dshCli;
    fs::path harnessRoot;
    fs::path desktopDir;
    fs::path dshHome;
    fs::path appDataSettings;
    std::vector<std::string> probedDesktopDirs;
};

static bool IsValidDesktopDir(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;
    return fs::is_regular_file(dir / "cordis.patch.yml", ec) || fs::is_regular_file(dir / "package.json", ec);
}

static void AddUniqueCandidate(std::vector<fs::path>& list, const fs::path& p) {
    if (p.empty()) return;
    std::error_code ec;
    fs::path norm = fs::absolute(p, ec).lexically_normal();
    if (ec) norm = p.lexically_normal();
    std::string key = ToLowerAscii(PathToUtf8(norm));
    for (const auto& existing : list) {
        if (ToLowerAscii(PathToUtf8(existing)) == key) return;
    }
    list.push_back(norm);
}

static bool ResolveHarnessCli(const std::string& inputPath, fs::path& outCli, fs::path& outRoot) {
    std::vector<std::string> candidates;
    if (!inputPath.empty()) candidates.push_back(inputPath);

    wchar_t found[32768] = {};
    if (SearchPathW(nullptr, L"dsh.cmd", nullptr, 32768, found, nullptr)) candidates.push_back(WideToUtf8(found));
    if (SearchPathW(nullptr, L"dsh.exe", nullptr, 32768, found, nullptr)) candidates.push_back(WideToUtf8(found));

    std::string localApp = GetEnvUtf8(L"LOCALAPPDATA");
    if (!localApp.empty()) candidates.push_back(PathToUtf8(fs::path(Utf8ToWide(localApp)) / "Programs" / "DeepSeek Harness"));
    std::string progFiles = GetEnvUtf8(L"ProgramFiles");
    if (!progFiles.empty()) candidates.push_back(PathToUtf8(fs::path(Utf8ToWide(progFiles)) / "DeepSeek Harness"));

    std::error_code ec;
    for (const auto& raw : candidates) {
        if (raw.empty()) continue;
        fs::path p(Utf8ToWide(raw));
        if (fs::is_directory(p, ec)) {
            for (const fs::path& rel : {fs::path("resources/runtime/cli/bin/dsh.cmd"),
                                        fs::path("resources/runtime/cli/bin/dsh.exe"),
                                        fs::path("dsh.cmd"),
                                        fs::path("dsh.exe")}) {
                fs::path cand = p / rel;
                if (fs::is_regular_file(cand, ec)) {
                    outCli = fs::absolute(cand, ec).lexically_normal();
                    outRoot = fs::absolute(p, ec).lexically_normal();
                    return true;
                }
            }
            continue;
        }
        if (fs::is_regular_file(p, ec)) {
            std::string fname = ToLowerAscii(PathToUtf8(p.filename()));
            if (fname == "deepseek harness.exe") {
                fs::path cand = p.parent_path() / "resources/runtime/cli/bin/dsh.cmd";
                if (!fs::is_regular_file(cand, ec)) cand = p.parent_path() / "resources/runtime/cli/bin/dsh.exe";
                if (fs::is_regular_file(cand, ec)) {
                    outCli = fs::absolute(cand, ec).lexically_normal();
                    outRoot = fs::absolute(p.parent_path(), ec).lexically_normal();
                    return true;
                }
            } else {
                outCli = fs::absolute(p, ec).lexically_normal();
                // Derive install root if standard layout: <root>/resources/runtime/cli/bin/dsh.cmd
                fs::path cur = outCli.parent_path();
                if (ToLowerAscii(PathToUtf8(cur.filename())) == "bin" &&
                    ToLowerAscii(PathToUtf8(cur.parent_path().filename())) == "cli" &&
                    ToLowerAscii(PathToUtf8(cur.parent_path().parent_path().filename())) == "runtime" &&
                    ToLowerAscii(PathToUtf8(cur.parent_path().parent_path().parent_path().filename())) == "resources") {
                    outRoot = cur.parent_path().parent_path().parent_path().parent_path();
                } else {
                    outRoot = outCli.parent_path();
                }
                return true;
            }
        }
    }
    return false;
}

static bool IsReservedProfileName(const std::string& name) {
    std::string low = ToLowerAscii(name);
    return low == "desktop" || low == "web" || low == "headless" ||
           low == "acp" || low == "sdk" || low == "sdk-minimal";
}

// ---------------------------------------------------------------------------
// YAML patch entry parsing and Desktop -> CLI transformation
// ---------------------------------------------------------------------------

struct YamlEntry {
    std::vector<std::string> lines;
    std::string id;
    std::string name;
    bool hasDisabledTrue = false;
};

static std::string StripQuotesAndComment(const std::string& raw) {
    std::string s = Trim(raw);
    if (s.empty()) return "";
    if (s.front() == '"' || s.front() == '\'') {
        char q = s.front();
        size_t end = s.find(q, 1);
        if (end != std::string::npos) return s.substr(1, end - 1);
        return s.substr(1);
    }
    size_t hash = s.find(" #");
    if (hash != std::string::npos) s = Trim(s.substr(0, hash));
    return s;
}

static std::string ExtractEntryScalar(const std::vector<std::string>& lines, const std::string& key) {
    std::string prefix = key + ":";
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string t = Trim(lines[i]);
        if (i == 0 && StartsWith(t, "-")) {
            t = Trim(t.substr(1));
        } else {
            // Only inspect top-level fields of the entry (2-space indent, before nested config)
            if (lines[i].size() < 2 || lines[i][0] != ' ' || lines[i][1] != ' ') continue;
            if (lines[i].size() >= 3 && (lines[i][2] == ' ' || lines[i][2] == '\t')) continue;
        }
        if (StartsWith(t, prefix)) {
            return StripQuotesAndComment(t.substr(prefix.size()));
        }
    }
    return "";
}

static bool ParseYamlEntries(const std::string& rawText, std::vector<std::string>& headerComments,
                             std::vector<YamlEntry>& entries) {
    std::string text;
    text.reserve(rawText.size());
    for (char ch : rawText) {
        if (ch != '\r') text.push_back(ch);
    }
    std::istringstream iss(text);
    std::string line;
    bool inEntries = false;
    while (std::getline(iss, line)) {
        if (!inEntries) {
            std::string trimmed = Trim(line);
            if (trimmed == "[]") return true;
            if (line.size() >= 2 && line[0] == '-' && (line[1] == ' ' || line[1] == '\t')) {
                inEntries = true;
            } else {
                if (!trimmed.empty() && trimmed[0] == '#') headerComments.push_back(line);
                continue;
            }
        }
        if (line.size() >= 2 && line[0] == '-' && (line[1] == ' ' || line[1] == '\t')) {
            entries.emplace_back();
            entries.back().lines.push_back(line);
        } else if (!entries.empty()) {
            entries.back().lines.push_back(line);
        }
    }
    for (auto& e : entries) {
        while (!e.lines.empty() && Trim(e.lines.back()).empty()) e.lines.pop_back();
        e.id = ExtractEntryScalar(e.lines, "id");
        e.name = ExtractEntryScalar(e.lines, "name");
        std::string dis = ToLowerAscii(ExtractEntryScalar(e.lines, "disabled"));
        e.hasDisabledTrue = (dis == "true");
    }
    return true;
}

static bool IsUiOnlyEntry(const YamlEntry& e) {
    std::string lid = ToLowerAscii(e.id);
    std::string lname = ToLowerAscii(e.name);
    if (StartsWith(lid, "ui-")) return true;
    if (lname.find("dsh-client-ui") != std::string::npos) return true;
    if (lname.find("dsh-web-app") != std::string::npos) return true;
    return false;
}

static bool IsUiOrRetiredBundle(const std::string& bundle) {
    std::string b = ToLowerAscii(bundle);
    if (b == "@deepseek-ai/dsh-web-app" || b == "@deepseek-ai/dsh-acp-app" ||
        b == "@deepseek-ai/dsh-sdk-app" || b == "@deepseek-ai/dsh-sdk-minimal") {
        return true;
    }
    if (b.find("client-ui") != std::string::npos || b.find("web-app") != std::string::npos) return true;
    if (b == "@deepseek-ai/dsh-experimental-schedule-bundle" ||
        b == "@deepseek-ai/dsh-experimental-agent-team-profile") {
        return true;
    }
    return false;
}

static std::string NormalizeOpenAiBaseUrl(const std::string& rawUrl, bool& changed) {
    changed = false;
    std::string val = StripQuotesAndComment(rawUrl);
    if (!StartsWith(ToLowerAscii(val), "http://") && !StartsWith(ToLowerAscii(val), "https://")) {
        return rawUrl;
    }
    size_t schemeEnd = val.find("://");
    size_t pathStart = val.find('/', schemeEnd + 3);
    if (pathStart == std::string::npos) {
        changed = true;
        return val + "/v1";
    }
    if (pathStart == val.size() - 1) {
        changed = true;
        return val + "v1";
    }
    return rawUrl;
}

static int LeadingSpaces(const std::string& line) {
    int n = 0;
    while (n < static_cast<int>(line.size()) && line[static_cast<size_t>(n)] == ' ') ++n;
    return n;
}

static void PatchAgentDefaultModel(YamlEntry& entry, const std::string& provider,
                                   const std::string& model, const std::string& effort) {
    if (provider.empty() && model.empty() && effort.empty()) return;
    int configIdx = -1;
    int configIndent = 0;
    for (size_t i = 0; i < entry.lines.size(); ++i) {
        if (Trim(entry.lines[i]) == "config:") {
            configIdx = static_cast<int>(i);
            configIndent = LeadingSpaces(entry.lines[i]);
            break;
        }
    }
    if (configIdx < 0) {
        entry.lines.push_back("  config:");
        configIdx = static_cast<int>(entry.lines.size()) - 1;
        configIndent = 2;
    }
    std::string childPad(static_cast<size_t>(configIndent + 2), ' ');
    auto setField = [&](const std::string& key, const std::string& value) {
        if (value.empty()) return;
        std::string prefix = key + ":";
        for (size_t i = static_cast<size_t>(configIdx + 1); i < entry.lines.size(); ++i) {
            std::string t = Trim(entry.lines[i]);
            if (t.empty() || t[0] == '#') continue;
            int ind = LeadingSpaces(entry.lines[i]);
            if (ind <= configIndent) break;
            if (ind == configIndent + 2 && StartsWith(t, prefix)) {
                entry.lines[i] = childPad + key + ": " + value;
                return;
            }
        }
        entry.lines.insert(entry.lines.begin() + configIdx + 1, childPad + key + ": " + value);
    };
    if (!effort.empty()) setField("reasoningEffort", effort);
    if (!model.empty()) setField("model", model);
    if (!provider.empty()) setField("provider", provider);
}

static int NormalizeLlmPiAiUrls(YamlEntry& entry) {
    int normalizedCount = 0;
    // Track per-provider block under config.providers: look for `api: openai-completions` and `baseURL: ...`
    for (size_t i = 0; i < entry.lines.size(); ++i) {
        std::string t = Trim(entry.lines[i]);
        if (!StartsWith(t, "baseURL:")) continue;
        int myIndent = LeadingSpaces(entry.lines[i]);
        // Scan sibling lines inside the same provider block for `api:`
        bool isOpenAiCompletions = false;
        size_t blockStart = i;
        while (blockStart > 0) {
            std::string prevT = Trim(entry.lines[blockStart - 1]);
            if (!prevT.empty() && prevT[0] != '#' && LeadingSpaces(entry.lines[blockStart - 1]) < myIndent) break;
            --blockStart;
        }
        for (size_t j = blockStart; j < entry.lines.size(); ++j) {
            std::string jt = Trim(entry.lines[j]);
            if (jt.empty() || jt[0] == '#') continue;
            int jInd = LeadingSpaces(entry.lines[j]);
            if (j > blockStart && jInd < myIndent) break;
            if (jInd == myIndent && StartsWith(jt, "api:")) {
                std::string apiVal = ToLowerAscii(StripQuotesAndComment(jt.substr(4)));
                if (apiVal == "openai-completions") isOpenAiCompletions = true;
            }
        }
        if (isOpenAiCompletions) {
            std::string val = Trim(t.substr(8));
            bool changed = false;
            std::string next = NormalizeOpenAiBaseUrl(val, changed);
            if (changed) {
                entry.lines[i] = std::string(static_cast<size_t>(myIndent), ' ') + "baseURL: " + next;
                ++normalizedCount;
            }
        }
    }
    return normalizedCount;
}

static void EnsureEnabledFlag(YamlEntry& entry) {
    for (size_t i = 0; i < entry.lines.size(); ++i) {
        std::string t = Trim(entry.lines[i]);
        if (i > 0 && LeadingSpaces(entry.lines[i]) == 2 && StartsWith(t, "disabled:")) {
            entry.lines[i] = "  disabled: false";
            return;
        }
    }
    entry.lines.push_back("  disabled: false");
}

// ---------------------------------------------------------------------------
// CLI entrypoint
// ---------------------------------------------------------------------------

struct Options {
    std::string harnessPath;
    std::string configPath;
    std::string dshHome;
    std::string desktopDir;
    std::string profile;
    std::string provider;
    std::string model;
    std::string effort;
    bool normalizeV1 = true;
    bool runInit = true;
    bool runInstall = true;
    bool runValidate = true;
    bool updateConfig = false;
    bool dryRun = false;
    bool jsonOut = false;
    bool pauseOnExit = false;
    bool help = false;
    bool version = false;
};

static void PrintHelp() {
    std::cout <<
        "dsh-desktop-import — Convert DeepSeek Desktop config to a headless DeepSeek Harness CLI profile\n\n"
        "Usage:\n"
        "  dsh-desktop-import [options]\n\n"
        "Options:\n"
        "  --harness PATH       DeepSeek Harness dir, DeepSeek Harness.exe, or dsh.cmd\n"
        "  --config PATH        Path to agent.config.json (auto-checks cwd and exe dir)\n"
        "  --dsh-home PATH      Override target DSH_HOME directory\n"
        "  --desktop-dir PATH   Override source Desktop profile directory\n"
        "  --profile NAME       Target CLI profile name (default: agent.config harness.profile or local-agent-cli)\n"
        "  --provider NAME      Optional override for agent-default-model provider\n"
        "  --model ID           Optional override for agent-default-model model\n"
        "  --effort LEVEL       Optional override for agent-default-model reasoningEffort\n"
        "  --no-v1-normalize    Do not append /v1 to bare openai-completions baseURL\n"
        "  --no-init            Do not run `dsh <profile> --from-default-profile headless --help`\n"
        "  --no-install         Do not run `dsh plugin --profile <profile> install` for dependencies\n"
        "  --no-validate        Do not run `dsh --profile <profile> --dump-config` validation\n"
        "  --update-config      Write detected harness.path (if empty) & harness.profile into agent.config.json\n"
        "  --dry-run            Preview converted files without writing anything\n"
        "  --json               Print structured JSON summary\n"
        "  --pause              Wait for Enter before exiting\n"
        "  --version            Print version and exit\n"
        "  -h, --help           Show this help\n";
}

static bool ParseArgs(int argc, wchar_t** argv, Options& opts, std::string& err) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = WideToUtf8(argv[i]);
        auto takeVal = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) { err = "missing value for " + arg; return false; }
            dst = WideToUtf8(argv[++i]);
            return true;
        };
        if (arg == "-h" || arg == "--help") opts.help = true;
        else if (arg == "--version") opts.version = true;
        else if (arg == "--harness") { if (!takeVal(opts.harnessPath)) return false; }
        else if (arg == "--config") { if (!takeVal(opts.configPath)) return false; }
        else if (arg == "--dsh-home") { if (!takeVal(opts.dshHome)) return false; }
        else if (arg == "--desktop-dir") { if (!takeVal(opts.desktopDir)) return false; }
        else if (arg == "--profile") { if (!takeVal(opts.profile)) return false; }
        else if (arg == "--provider") { if (!takeVal(opts.provider)) return false; }
        else if (arg == "--model") { if (!takeVal(opts.model)) return false; }
        else if (arg == "--effort") { if (!takeVal(opts.effort)) return false; }
        else if (arg == "--no-v1-normalize") opts.normalizeV1 = false;
        else if (arg == "--no-init") opts.runInit = false;
        else if (arg == "--no-install") opts.runInstall = false;
        else if (arg == "--no-validate") opts.runValidate = false;
        else if (arg == "--update-config") opts.updateConfig = true;
        else if (arg == "--dry-run") opts.dryRun = true;
        else if (arg == "--json") opts.jsonOut = true;
        else if (arg == "--pause") opts.pauseOnExit = true;
        else { err = "unknown option: " + arg; return false; }
    }
    return true;
}

static bool IsStandaloneConsoleOwner() {
    DWORD pids[4]{};
    DWORD count = GetConsoleProcessList(pids, 4);
    return count == 1;
}

} // namespace dsh_import

int wmain(int argc, wchar_t** argv) {
    using namespace dsh_import;
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    Options opts;
    std::string argErr;
    if (!ParseArgs(argc, argv, opts, argErr)) {
        std::cerr << "error: " << argErr << "\n";
        return 2;
    }
    if (opts.help) {
        PrintHelp();
        return 0;
    }
    if (opts.version) {
        std::cout << "dsh-desktop-import 1.0.0\n";
        return 0;
    }

    const bool autoPause = (argc == 1 && !opts.jsonOut && IsStandaloneConsoleOwner());
    auto maybePause = [&]() {
        if (opts.pauseOnExit || autoPause) {
            std::cout << "\nPress Enter to exit...";
            std::string dummy;
            std::getline(std::cin, dummy);
        }
    };

    Json report = Json::Object();
    report["ok"] = Json::Bool(false);

    auto fail = [&](const std::string& msg) -> int {
        report["error"] = Json::String(msg);
        if (opts.jsonOut) {
            std::cout << report.Dump(2) << "\n";
        } else {
            std::cerr << "ERROR: " << msg << "\n";
        }
        maybePause();
        return 1;
    };

    try {
        std::error_code ec;
        Discovery disc;

        // 1. Load agent.config.json if available
        std::vector<fs::path> configCandidates;
        if (!opts.configPath.empty()) {
            configCandidates.emplace_back(Utf8ToWide(opts.configPath));
        } else {
            configCandidates.push_back(fs::current_path(ec) / "agent.config.json");
            configCandidates.push_back(ExePath().parent_path() / "agent.config.json");
        }
        Json agentCfg;
        bool hasAgentCfg = false;
        for (const auto& cand : configCandidates) {
            if (!cand.empty() && fs::is_regular_file(cand, ec)) {
                std::string rawCfg, jerr;
                if (ReadFileUtf8(cand, rawCfg) && Json::Parse(rawCfg, agentCfg, jerr) && agentCfg.IsObject()) {
                    disc.configPath = fs::absolute(cand, ec).lexically_normal();
                    hasAgentCfg = true;
                    if (const Json* h = agentCfg.Find("harness"); h && h->IsObject()) {
                        disc.configHarnessPath = h->Find("path") ? h->Find("path")->AsString() : "";
                        disc.configHarnessProfile = h->Find("profile") ? h->Find("profile")->AsString() : "";
                    }
                    break;
                }
            }
        }

        // 2. Locate DeepSeek Harness CLI & installation root
        std::string harnessInput = !opts.harnessPath.empty() ? opts.harnessPath : disc.configHarnessPath;
        if (!ResolveHarnessCli(harnessInput, disc.dshCli, disc.harnessRoot)) {
            return fail("DeepSeek Harness CLI (dsh.cmd / dsh.exe) not found. Pass --harness <path> or configure harness.path in agent.config.json.");
        }

        // 3. Search for DeepSeek Desktop profile directory
        std::vector<fs::path> desktopCandidates;
        if (!opts.desktopDir.empty()) {
            AddUniqueCandidate(desktopCandidates, fs::path(Utf8ToWide(opts.desktopDir)));
        } else {
            if (!opts.dshHome.empty()) {
                AddUniqueCandidate(desktopCandidates, fs::path(Utf8ToWide(opts.dshHome)) / "profiles" / "desktop");
            }
            std::string envDshHome = GetEnvUtf8(L"DSH_HOME");
            if (!envDshHome.empty()) {
                AddUniqueCandidate(desktopCandidates, fs::path(Utf8ToWide(envDshHome)) / "profiles" / "desktop");
            }
            if (!disc.harnessRoot.empty()) {
                AddUniqueCandidate(desktopCandidates, disc.harnessRoot / ".dsh" / "profiles" / "desktop");
                AddUniqueCandidate(desktopCandidates, disc.harnessRoot / "dsh-home" / "profiles" / "desktop");
                AddUniqueCandidate(desktopCandidates, disc.harnessRoot / "data" / ".dsh" / "profiles" / "desktop");
                AddUniqueCandidate(desktopCandidates, disc.harnessRoot / "profiles" / "desktop");
                if (disc.harnessRoot.has_parent_path()) {
                    AddUniqueCandidate(desktopCandidates, disc.harnessRoot.parent_path() / ".dsh" / "profiles" / "desktop");
                }
                // Check direct subdirs inside harnessRoot (depth 1) for a portable .dsh/profiles/desktop
                for (const auto& entry : fs::directory_iterator(disc.harnessRoot, fs::directory_options::skip_permission_denied, ec)) {
                    if (!entry.is_directory(ec)) continue;
                    std::string dn = ToLowerAscii(PathToUtf8(entry.path().filename()));
                    if (dn == "resources" || dn == "locales" || dn == "node_modules") continue;
                    AddUniqueCandidate(desktopCandidates, entry.path() / ".dsh" / "profiles" / "desktop");
                    AddUniqueCandidate(desktopCandidates, entry.path() / "profiles" / "desktop");
                }
            }
            std::string userProf = GetEnvUtf8(L"USERPROFILE");
            if (!userProf.empty()) {
                AddUniqueCandidate(desktopCandidates, fs::path(Utf8ToWide(userProf)) / ".dsh" / "profiles" / "desktop");
            }
        }

        for (const auto& cand : desktopCandidates) {
            disc.probedDesktopDirs.push_back(PathToUtf8(cand));
            if (IsValidDesktopDir(cand)) {
                disc.desktopDir = cand;
                break;
            }
        }
        if (disc.desktopDir.empty()) {
            return fail("DeepSeek Desktop profile (profiles/desktop/cordis.patch.yml) not found across Harness or user directories.");
        }

        std::string appData = GetEnvUtf8(L"APPDATA");
        if (!appData.empty()) {
            fs::path ad = fs::path(Utf8ToWide(appData)) / "@deepseek-ai" / "dsh-desktop" / "desktop" / "settings.json";
            if (fs::is_regular_file(ad, ec)) disc.appDataSettings = ad;
        }

        // 4. Resolve target DSH_HOME & target profile name
        if (!opts.dshHome.empty()) {
            disc.dshHome = fs::absolute(fs::path(Utf8ToWide(opts.dshHome)), ec).lexically_normal();
        } else if (!GetEnvUtf8(L"DSH_HOME").empty()) {
            disc.dshHome = fs::absolute(fs::path(Utf8ToWide(GetEnvUtf8(L"DSH_HOME"))), ec).lexically_normal();
        } else if (ToLowerAscii(PathToUtf8(disc.desktopDir.filename())) == "desktop" &&
                   ToLowerAscii(PathToUtf8(disc.desktopDir.parent_path().filename())) == "profiles") {
            disc.dshHome = disc.desktopDir.parent_path().parent_path();
        } else {
            disc.dshHome = fs::path(Utf8ToWide(GetEnvUtf8(L"USERPROFILE"))) / ".dsh";
        }

        std::string targetProfile = opts.profile;
        if (targetProfile.empty() && !disc.configHarnessProfile.empty() && !IsReservedProfileName(disc.configHarnessProfile)) {
            targetProfile = disc.configHarnessProfile;
        }
        if (targetProfile.empty()) targetProfile = "local-agent-cli";
        if (IsReservedProfileName(targetProfile)) {
            return fail("Target profile name '" + targetProfile + "' is a reserved shipped profile; choose a custom name like 'local-agent-cli'.");
        }
        if (targetProfile.find_first_of("\\/:*?\"<>| ") != std::string::npos) {
            return fail("Invalid characters in target profile name: " + targetProfile);
        }

        fs::path targetDir = disc.dshHome / "profiles" / Utf8ToWide(targetProfile);

        // 5. Read and convert Desktop cordis.patch.yml
        fs::path srcPatchPath = disc.desktopDir / "cordis.patch.yml";
        std::vector<std::string> headerComments;
        std::vector<YamlEntry> srcEntries;
        if (fs::is_regular_file(srcPatchPath, ec)) {
            std::string rawPatch;
            if (!ReadFileUtf8(srcPatchPath, rawPatch)) return fail("Failed to read " + PathToUtf8(srcPatchPath));
            ParseYamlEntries(rawPatch, headerComments, srcEntries);
        }

        std::vector<YamlEntry> keptEntries;
        std::vector<std::string> strippedIds;
        std::vector<std::string> keptIds;
        bool credDisabledInDesktop = false;
        bool authDisabledInDesktop = false;
        bool acctDisabledInDesktop = false;
        int normalizedUrls = 0;

        for (auto entry : srcEntries) {
            if (IsUiOnlyEntry(entry)) {
                strippedIds.push_back(entry.id.empty() ? entry.name : entry.id);
                continue;
            }
            if (entry.id == "credentials" && entry.hasDisabledTrue) credDisabledInDesktop = true;
            if (entry.id == "authorization" && entry.hasDisabledTrue) authDisabledInDesktop = true;
            if (entry.id == "deepseek-account" && entry.hasDisabledTrue) acctDisabledInDesktop = true;

            if (entry.id == "agent-default-model") {
                PatchAgentDefaultModel(entry, opts.provider, opts.model, opts.effort);
            } else if (entry.id == "llm-pi-ai" && opts.normalizeV1) {
                normalizedUrls += NormalizeLlmPiAiUrls(entry);
            }
            keptIds.push_back(entry.id.empty() ? entry.name : entry.id);
            keptEntries.push_back(std::move(entry));
        }

        auto ensureHeadlessAuthEntry = [&](const std::string& id, bool desktopDisabled) {
            if (desktopDisabled) return;
            for (auto& e : keptEntries) {
                if (e.id == id) {
                    EnsureEnabledFlag(e);
                    return;
                }
            }
            YamlEntry extra;
            extra.id = id;
            extra.lines = {"- id: " + id, "  disabled: false"};
            keptEntries.push_back(std::move(extra));
            keptIds.push_back(id);
        };
        ensureHeadlessAuthEntry("credentials", credDisabledInDesktop);
        ensureHeadlessAuthEntry("authorization", authDisabledInDesktop);
        ensureHeadlessAuthEntry("deepseek-account", acctDisabledInDesktop);

        std::ostringstream patchOut;
        patchOut << "# Migrated from DeepSeek Desktop (" << PathToUtf8(disc.desktopDir)
                 << "); desktop files remain unchanged.\n";
        if (keptEntries.empty()) {
            patchOut << "[]\n";
        } else {
            for (const auto& entry : keptEntries) {
                for (const auto& ln : entry.lines) {
                    patchOut << ln << "\n";
                }
            }
        }
        std::string patchYaml = patchOut.str();

        // 6. Read Desktop package.json for non-UI bundles & dependencies
        fs::path srcPkgPath = disc.desktopDir / "package.json";
        Json desktopPkg = Json::Object();
        if (fs::is_regular_file(srcPkgPath, ec)) {
            std::string rawPkg, jerr;
            if (!ReadFileUtf8(srcPkgPath, rawPkg) || !Json::Parse(rawPkg, desktopPkg, jerr)) {
                return fail("Failed to parse " + PathToUtf8(srcPkgPath) + ": " + jerr);
            }
        }

        std::vector<std::string> extraBundles;
        std::vector<std::string> skippedBundles;
        if (const Json* dshNode = desktopPkg.Find("dsh"); dshNode && dshNode->IsObject()) {
            if (const Json* prof = dshNode->Find("profile"); prof && prof->IsObject()) {
                if (const Json* bundles = prof->Find("bundles"); bundles && bundles->IsArray()) {
                    for (const auto& item : bundles->items) {
                        std::string b = item.AsString();
                        if (b.empty() || b == "@deepseek-ai/dsh-base" || b == "@deepseek-ai/dsh-headless") continue;
                        if (IsUiOrRetiredBundle(b)) {
                            skippedBundles.push_back(b);
                        } else {
                            extraBundles.push_back(b);
                        }
                    }
                }
            }
        }

        Json keptDeps = Json::Object();
        if (const Json* deps = desktopPkg.Find("dependencies"); deps && deps->IsObject()) {
            for (const auto& [k, v] : deps->members) {
                std::string lk = ToLowerAscii(k);
                if (lk.find("client-ui") != std::string::npos || lk.find("web-app") != std::string::npos) continue;
                keptDeps[k] = v;
            }
        }

        auto buildPackageJson = [&](const Json* headlessTemplate) -> Json {
            Json out = (headlessTemplate && headlessTemplate->IsObject()) ? *headlessTemplate : Json::Object();
            out["name"] = Json::String("dsh-profile-" + targetProfile);
            out["private"] = Json::Bool(true);
            out["dependencies"] = keptDeps;
            Json bundlesArr = Json::Array();
            std::set<std::string> seen;
            auto pushBundle = [&](const std::string& b) {
                if (seen.insert(b).second) bundlesArr.Push(Json::String(b));
            };
            pushBundle("@deepseek-ai/dsh-base");
            pushBundle("@deepseek-ai/dsh-headless");
            if (const Json* dshNode = out.Find("dsh"); dshNode && dshNode->IsObject()) {
                if (const Json* prof = dshNode->Find("profile"); prof && prof->IsObject()) {
                    if (const Json* tmplBundles = prof->Find("bundles"); tmplBundles && tmplBundles->IsArray()) {
                        for (const auto& b : tmplBundles->items) {
                            if (!b.AsString().empty()) pushBundle(b.AsString());
                        }
                    }
                }
            }
            for (const auto& b : extraBundles) pushBundle(b);
            Json profObj = Json::Object();
            profObj["bundles"] = bundlesArr;
            Json dshObj = Json::Object();
            dshObj["profile"] = profObj;
            out["dsh"] = dshObj;
            return out;
        };

        // Populate report metadata
        report["harness_cli"] = Json::String(PathToUtf8(disc.dshCli));
        report["harness_root"] = Json::String(PathToUtf8(disc.harnessRoot));
        report["desktop_dir"] = Json::String(PathToUtf8(disc.desktopDir));
        report["dsh_home"] = Json::String(PathToUtf8(disc.dshHome));
        report["target_profile"] = Json::String(targetProfile);
        report["target_dir"] = Json::String(PathToUtf8(disc.dshHome / "profiles" / Utf8ToWide(targetProfile)));
        report["normalized_urls"] = Json::Number(normalizedUrls);
        if (!disc.appDataSettings.empty()) report["appdata_settings"] = Json::String(PathToUtf8(disc.appDataSettings));
        Json arrStripped = Json::Array();
        for (const auto& s : strippedIds) arrStripped.Push(Json::String(s));
        report["stripped_ui_entries"] = arrStripped;
        Json arrKept = Json::Array();
        for (const auto& s : keptIds) arrKept.Push(Json::String(s));
        report["kept_entries"] = arrKept;
        Json arrSkippedBundles = Json::Array();
        for (const auto& s : skippedBundles) arrSkippedBundles.Push(Json::String(s));
        report["skipped_ui_bundles"] = arrSkippedBundles;

        std::map<std::wstring, std::wstring> dshEnv;
        dshEnv[L"DSH_HOME"] = disc.dshHome.wstring();

        if (opts.dryRun) {
            Json previewPkg = buildPackageJson(nullptr);
            report["ok"] = Json::Bool(true);
            report["dry_run"] = Json::Bool(true);
            report["package_json"] = previewPkg;
            report["cordis_patch_yml"] = Json::String(patchYaml);
            if (opts.jsonOut) {
                std::cout << report.Dump(2) << "\n";
            } else {
                std::cout << "[DRY RUN] No files modified.\n"
                          << "  Harness CLI  : " << PathToUtf8(disc.dshCli) << "\n"
                          << "  Desktop dir  : " << PathToUtf8(disc.desktopDir) << "\n"
                          << "  Target home  : " << PathToUtf8(disc.dshHome) << "\n"
                          << "  Target dir   : " << PathToUtf8(targetDir) << "\n"
                          << "  Stripped UI  : " << strippedIds.size() << " entries\n"
                          << "  Kept entries : " << keptIds.size() << " entries\n\n"
                          << "--- package.json ---\n" << previewPkg.Dump(2) << "\n\n"
                          << "--- cordis.patch.yml ---\n" << patchYaml;
            }
            maybePause();
            return 0;
        }

        // 7. Backup existing target profile files before overwriting
        fs::path backupDir;
        if (fs::is_directory(targetDir, ec)) {
            bool hasExisting = fs::is_regular_file(targetDir / "cordis.patch.yml", ec) ||
                               fs::is_regular_file(targetDir / "package.json", ec);
            if (hasExisting) {
                backupDir = disc.dshHome / "profiles" / ".backups" /
                            Utf8ToWide(targetProfile + "-" + TimestampTag());
                fs::create_directories(backupDir, ec);
                if (fs::is_regular_file(targetDir / "cordis.patch.yml", ec)) {
                    fs::copy_file(targetDir / "cordis.patch.yml", backupDir / "cordis.patch.yml",
                                  fs::copy_options::overwrite_existing, ec);
                }
                if (fs::is_regular_file(targetDir / "package.json", ec)) {
                    fs::copy_file(targetDir / "package.json", backupDir / "package.json",
                                  fs::copy_options::overwrite_existing, ec);
                }
                report["backup_dir"] = Json::String(PathToUtf8(backupDir));
            }
        }

        // 8. Initialize target profile from shipped headless template via dsh CLI
        if (opts.runInit) {
            std::wstring initCmd = BuildDshCommand(disc.dshCli, {targetProfile, "--from-default-profile", "headless", "--help"});
            ProcessResult initRes = RunProcessCapture(initCmd, disc.harnessRoot, dshEnv);
            if (!initRes.launch_error.empty() || initRes.exit_code != 0) {
                return fail("Failed to initialize headless profile via dsh: " +
                            (initRes.launch_error.empty() ? initRes.stderr_text + initRes.stdout_text : initRes.launch_error));
            }
        } else {
            fs::create_directories(targetDir, ec);
            if (!fs::is_regular_file(targetDir / "cordis.yml", ec)) {
                WriteFileUtf8(targetDir / "cordis.yml",
                              "# dsh profile root — an empty entry list.\n[]\n");
            }
            if (!fs::is_regular_file(targetDir / "pnpm-workspace.yaml", ec)) {
                WriteFileUtf8(targetDir / "pnpm-workspace.yaml",
                              "packages:\n  - .\n\nnodeLinker: hoisted\nautoInstallPeers: false\n");
            }
        }

        Json tmplPkg;
        bool hasTmplPkg = false;
        if (fs::is_regular_file(targetDir / "package.json", ec)) {
            std::string raw, jerr;
            if (ReadFileUtf8(targetDir / "package.json", raw) && Json::Parse(raw, tmplPkg, jerr)) {
                hasTmplPkg = true;
            }
        }
        Json finalPkg = buildPackageJson(hasTmplPkg ? &tmplPkg : nullptr);
        if (!WriteFileUtf8(targetDir / "package.json", finalPkg.Dump(2) + "\n")) {
            return fail("Failed to write " + PathToUtf8(targetDir / "package.json"));
        }
        if (!WriteFileUtf8(targetDir / "cordis.patch.yml", patchYaml)) {
            return fail("Failed to write " + PathToUtf8(targetDir / "cordis.patch.yml"));
        }

        // 9. Install non-UI plugin dependencies if any
        if (opts.runInstall && !keptDeps.members.empty()) {
            std::wstring instCmd = BuildDshCommand(disc.dshCli, {"plugin", "--profile", targetProfile, "install"});
            ProcessResult instRes = RunProcessCapture(instCmd, targetDir, dshEnv);
            report["install_exit_code"] = Json::Number(instRes.exit_code);
            if (!instRes.launch_error.empty() || instRes.exit_code != 0) {
                return fail("Plugin dependency install failed (`dsh plugin --profile " + targetProfile + " install`): " +
                            (instRes.launch_error.empty() ? instRes.stderr_text + instRes.stdout_text : instRes.launch_error));
            }
        }

        // 10. Validate composed profile via dsh --profile <target> --dump-config
        if (opts.runValidate) {
            std::wstring dumpCmd = BuildDshCommand(disc.dshCli, {"--profile", targetProfile, "--dump-config"});
            ProcessResult dumpRes = RunProcessCapture(dumpCmd, disc.harnessRoot, dshEnv);
            if (!dumpRes.launch_error.empty() || dumpRes.exit_code != 0 ||
                dumpRes.stdout_text.find("agent-default-model") == std::string::npos) {
                return fail("Validation via `dsh --profile " + targetProfile + " --dump-config` failed: " +
                            (dumpRes.launch_error.empty() ? dumpRes.stderr_text : dumpRes.launch_error));
            }
            report["validated"] = Json::Bool(true);
        }

        // 11. Optionally update agent.config.json
        if (opts.updateConfig && hasAgentCfg && !disc.configPath.empty()) {
            Json& h = agentCfg["harness"];
            if (disc.configHarnessPath.empty()) h["path"] = Json::String(PathToUtf8(disc.dshCli));
            h["profile"] = Json::String(targetProfile);
            if (WriteFileUtf8(disc.configPath, agentCfg.Dump(2) + "\n")) {
                report["updated_agent_config"] = Json::String(PathToUtf8(disc.configPath));
            }
        }

        report["ok"] = Json::Bool(true);
        if (opts.jsonOut) {
            std::cout << report.Dump(2) << "\n";
        } else {
            std::cout << "Desktop-to-CLI profile conversion succeeded!\n"
                      << "  Harness CLI     : " << PathToUtf8(disc.dshCli) << "\n"
                      << "  Desktop source  : " << PathToUtf8(disc.desktopDir) << "\n"
                      << "  Target profile  : " << targetProfile << " (" << PathToUtf8(targetDir) << ")\n"
                      << "  Stripped UI rows: " << strippedIds.size() << "\n"
                      << "  Kept patch rows : " << keptIds.size() << "\n"
                      << "  Normalized URLs : " << normalizedUrls << "\n";
            if (!backupDir.empty()) {
                std::cout << "  Backup saved    : " << PathToUtf8(backupDir) << "\n";
            }
            if (opts.runValidate) {
                std::cout << "  CLI validation  : PASS (`dsh --profile " << targetProfile << " --dump-config`)\n";
            }
            if (report.Find("updated_agent_config")) {
                std::cout << "  Updated config  : " << report["updated_agent_config"].AsString() << "\n";
            }
        }
        maybePause();
        return 0;
    } catch (const std::exception& ex) {
        return fail(ex.what());
    }
}
