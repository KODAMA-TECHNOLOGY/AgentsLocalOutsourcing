// dsh_agent.cpp — C++ control plane for the installed DeepSeek Harness CLI.
//
// Build (MinGW-w64):
//   g++ -std=c++20 -O2 -municode -static-libgcc -static-libstdc++ dsh_agent.cpp -o dsh-agent.exe ^
//       -lws2_32 -lwinhttp -lcomctl32 -lole32 -luuid -lshell32 -luser32 -lgdi32 -lcomdlg32 -ladvapi32
//
// This file intentionally uses only the C++ standard library and Windows system
// APIs. It has no third-party dependencies and no external runtime files.
//
// The program is:
//   * a CLI: ask/chat, config, skills, plugins, portmap, kobold, codex helpers;
//   * an OpenAI-compatible HTTP endpoint on :1145 for Codex and LAN clients;
//   * a small Win32 configuration GUI;
//   * a full-duplex TCP port mapper;
//   * a KoboldCpp process supervisor.
//
// The local agent is a subordinate of a stronger cloud LLM: it receives a small,
// concrete task, uses its own local tools, and returns only what the caller asked
// for (final text, thinking, tool detail, code, or a complete JSON record).

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <iphlpapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "iphlpapi.lib")

namespace la {

static std::atomic<bool> g_stopRequested{false};
static std::atomic<int> g_harnessCancellation{0};

static BOOL WINAPI ConsoleControlHandler(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        g_stopRequested = true;
        return TRUE;
    }
    return FALSE;
}

// ---------------------------------------------------------------------------
// UTF-8 <-> UTF-16
// ---------------------------------------------------------------------------

static std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                   static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) size = MultiByteToWideChar(CP_UTF8, 0, value.data(),
                                              static_cast<int>(value.size()), nullptr, 0);
    std::wstring output(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        output.data(), size);
    return output;
}

static std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                                   nullptr, 0, nullptr, nullptr);
    std::string output(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        output.data(), size, nullptr, nullptr);
    return output;
}

static std::string ToLowerAscii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

static std::string Trim(const std::string& value) {
    size_t start = 0;
    while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start]))) start++;
    size_t end = value.size();
    while (end > start && std::isspace(static_cast<unsigned char>(value[end - 1]))) end--;
    return value.substr(start, end - start);
}

static bool StartsWith(const std::string& value, const std::string& prefix) {
    return value.size() >= prefix.size() && value.compare(0, prefix.size(), prefix) == 0;
}

static bool EndsWith(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static std::string ReplaceAll(std::string value, const std::string& from, const std::string& to) {
    if (from.empty()) return value;
    size_t position = 0;
    while ((position = value.find(from, position)) != std::string::npos) {
        value.replace(position, from.size(), to);
        position += to.size();
    }
    return value;
}

static std::vector<std::string> Split(const std::string& value, char separator) {
    std::vector<std::string> output;
    std::string current;
    for (char c : value) {
        if (c == separator) {
            output.push_back(current);
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    output.push_back(current);
    return output;
}

static std::string Join(const std::vector<std::string>& values, const std::string& separator) {
    std::string output;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) output += separator;
        output += values[i];
    }
    return output;
}

static std::string NowIso8601() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02dT%02d:%02d:%02d.%03d",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buffer;
}

static int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

static std::string RandomId(const std::string& prefix = "") {
    GUID guid;
    CoCreateGuid(&guid);
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%08lx%04x%04x%02x%02x%02x%02x%02x%02x%02x%02x",
                  guid.Data1, guid.Data2, guid.Data3,
                  guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
                  guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
    return prefix + buffer;
}

static uint64_t Fnv1a(const std::string& value) {
    uint64_t hash = 1469598103934665603ull;
    for (unsigned char c : value) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

static std::filesystem::path ExePath() {
    wchar_t buffer[MAX_PATH * 4];
    DWORD length = GetModuleFileNameW(nullptr, buffer, static_cast<DWORD>(std::size(buffer)));
    return std::filesystem::path(std::wstring(buffer, length));
}

static std::filesystem::path ExeDir() {
    return ExePath().parent_path();
}

static std::filesystem::path ResolveRelative(const std::filesystem::path& base,
                                              const std::string& value) {
    if (value.empty()) return base;
    std::filesystem::path path = std::filesystem::path(Utf8ToWide(value));
    if (path.is_relative()) path = base / path;
    return path;
}

static std::string PathToUtf8(const std::filesystem::path& path) {
    return WideToUtf8(path.wstring());
}

static bool ReadFileUtf8(const std::filesystem::path& path, std::string& output) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    output = buffer.str();
    return true;
}

static bool WriteFileUtf8(const std::filesystem::path& path, const std::string& data) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
    CloseHandle(file);
    return ok && written == data.size();
}

static std::string LimitText(const std::string& value, size_t limit) {
    if (value.size() <= limit) return value;
    return value.substr(0, limit) + "\n... [truncated " +
           std::to_string(value.size() - limit) + " bytes]";
}

static std::wstring QuoteArg(const std::wstring& value) {
    if (value.empty()) return L"\"\"";
    if (value.find_first_of(L" \t\r\n\"") == std::wstring::npos) return value;
    std::wstring output = L"\"";
    int backslashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            output.append(backslashes * 2 + 1, L'\\');
            output.push_back(L'"');
            backslashes = 0;
        } else {
            output.append(backslashes, L'\\');
            backslashes = 0;
            output.push_back(c);
        }
    }
    output.append(backslashes * 2, L'\\');
    output.push_back(L'"');
    return output;
}

// ---------------------------------------------------------------------------
// Small lossless-enough JSON DOM
// ---------------------------------------------------------------------------

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<Json> items;
    std::vector<std::pair<std::string, Json>> members;

    Json() = default;
    Json(std::nullptr_t) : type(Type::Null) {}
    Json(bool value) : type(Type::Bool), boolean(value) {}
    Json(int value) : type(Type::Number), number(value) {}
    Json(int64_t value) : type(Type::Number), number(static_cast<double>(value)) {}
    Json(double value) : type(Type::Number), number(value) {}
    Json(const char* value) : type(Type::String), string(value ? value : "") {}
    Json(const std::string& value) : type(Type::String), string(value) {}

    static Json Array() {
        Json value;
        value.type = Type::Array;
        return value;
    }

    static Json Object() {
        Json value;
        value.type = Type::Object;
        return value;
    }

    bool IsNull() const { return type == Type::Null; }
    bool IsArray() const { return type == Type::Array; }
    bool IsObject() const { return type == Type::Object; }
    bool IsString() const { return type == Type::String; }
    bool IsNumber() const { return type == Type::Number; }

    const Json* Find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& entry : members) {
            if (entry.first == key) return &entry.second;
        }
        return nullptr;
    }

    Json* Find(const std::string& key) {
        if (type != Type::Object) return nullptr;
        for (auto& entry : members) {
            if (entry.first == key) return &entry.second;
        }
        return nullptr;
    }

    Json& operator[](const std::string& key) {
        if (type != Type::Object) {
            type = Type::Object;
            items.clear();
            members.clear();
        }
        for (auto& entry : members) {
            if (entry.first == key) return entry.second;
        }
        members.emplace_back(key, Json());
        return members.back().second;
    }

    const Json& operator[](const std::string& key) const {
        static const Json empty;
        const Json* found = Find(key);
        return found ? *found : empty;
    }

    Json& Push(Json value) {
        if (type != Type::Array) {
            type = Type::Array;
            members.clear();
            items.clear();
        }
        items.push_back(std::move(value));
        return items.back();
    }

    size_t Size() const {
        if (type == Type::Array) return items.size();
        if (type == Type::Object) return members.size();
        return 0;
    }

    std::string AsString(const std::string& fallback = "") const {
        if (type == Type::String) return string;
        if (type == Type::Number) {
            std::ostringstream out;
            out << std::setprecision(15) << number;
            return out.str();
        }
        if (type == Type::Bool) return boolean ? "true" : "false";
        return fallback;
    }

    double AsNumber(double fallback = 0.0) const {
        if (type == Type::Number) return number;
        if (type == Type::String) {
            try { return std::stod(string); } catch (...) { return fallback; }
        }
        if (type == Type::Bool) return boolean ? 1.0 : 0.0;
        return fallback;
    }

    bool AsBool(bool fallback = false) const {
        if (type == Type::Bool) return boolean;
        if (type == Type::Number) return number != 0.0;
        if (type == Type::String) {
            const std::string lower = ToLowerAscii(string);
            if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") return true;
            if (lower == "false" || lower == "0" || lower == "no" || lower == "off") return false;
        }
        return fallback;
    }

    std::string Dump(int indent = -1) const {
        std::string output;
        DumpTo(output, indent, 0);
        return output;
    }

    static bool Parse(const std::string& input, Json& output, std::string& error) {
        size_t position = 0;
        Parser parser{input, position, error};
        if (!parser.ParseValue(output, 0)) return false;
        parser.SkipWhitespace();
        if (position != input.size()) {
            error = "trailing characters after JSON value";
            return false;
        }
        return true;
    }

private:
    static void EscapeTo(const std::string& value, std::string& output) {
        output.push_back('"');
        for (unsigned char c : value) {
            switch (c) {
                case '"': output += "\\\""; break;
                case '\\': output += "\\\\"; break;
                case '\b': output += "\\b"; break;
                case '\f': output += "\\f"; break;
                case '\n': output += "\\n"; break;
                case '\r': output += "\\r"; break;
                case '\t': output += "\\t"; break;
                default:
                    if (c < 0x20) {
                        char buffer[8];
                        std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                        output += buffer;
                    } else {
                        output.push_back(static_cast<char>(c));
                    }
            }
        }
        output.push_back('"');
    }

    static void IndentTo(std::string& output, int indent, int depth) {
        if (indent < 0) return;
        output.push_back('\n');
        output.append(static_cast<size_t>(indent * depth), ' ');
    }

    void DumpTo(std::string& output, int indent, int depth) const {
        switch (type) {
            case Type::Null:
                output += "null";
                break;
            case Type::Bool:
                output += boolean ? "true" : "false";
                break;
            case Type::Number: {
                if (!std::isfinite(number)) {
                    output += "null";
                } else if (number == static_cast<int64_t>(number)) {
                    output += std::to_string(static_cast<int64_t>(number));
                } else {
                    std::ostringstream stream;
                    stream << std::setprecision(15) << number;
                    output += stream.str();
                }
                break;
            }
            case Type::String:
                EscapeTo(string, output);
                break;
            case Type::Array: {
                output.push_back('[');
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i) output.push_back(',');
                    IndentTo(output, indent, depth + 1);
                    items[i].DumpTo(output, indent, depth + 1);
                }
                if (!items.empty()) IndentTo(output, indent, depth);
                output.push_back(']');
                break;
            }
            case Type::Object: {
                output.push_back('{');
                for (size_t i = 0; i < members.size(); ++i) {
                    if (i) output.push_back(',');
                    IndentTo(output, indent, depth + 1);
                    EscapeTo(members[i].first, output);
                    output.push_back(':');
                    if (indent >= 0) output.push_back(' ');
                    members[i].second.DumpTo(output, indent, depth + 1);
                }
                if (!members.empty()) IndentTo(output, indent, depth);
                output.push_back('}');
                break;
            }
        }
    }

    struct Parser {
        const std::string& input;
        size_t& position;
        std::string& error;

        void SkipWhitespace() {
            while (position < input.size() &&
                   (input[position] == ' ' || input[position] == '\t' ||
                    input[position] == '\r' || input[position] == '\n')) {
                ++position;
            }
        }

        bool Fail(const std::string& message) {
            error = message + " at byte " + std::to_string(position);
            return false;
        }

        bool ParseValue(Json& output, int depth) {
            if (depth > 128) return Fail("JSON nesting is too deep");
            SkipWhitespace();
            if (position >= input.size()) return Fail("unexpected end of JSON");
            char c = input[position];
            if (c == 'n') return ParseLiteral("null", output, Type::Null);
            if (c == 't') return ParseLiteral("true", output, Type::Bool, true);
            if (c == 'f') return ParseLiteral("false", output, Type::Bool, false);
            if (c == '"') {
                output = Json::Object();
                output.type = Type::String;
                return ParseString(output.string);
            }
            if (c == '[') return ParseArray(output, depth);
            if (c == '{') return ParseObject(output, depth);
            if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(output);
            return Fail("unexpected JSON token");
        }

        bool ParseLiteral(const char* literal, Json& output, Type type, bool boolean = false) {
            const size_t length = std::strlen(literal);
            if (input.compare(position, length, literal) != 0) return Fail("invalid JSON literal");
            position += length;
            output.type = type;
            output.boolean = boolean;
            return true;
        }

        bool ParseString(std::string& output) {
            if (input[position] != '"') return Fail("expected string");
            ++position;
            output.clear();
            while (position < input.size()) {
                unsigned char c = static_cast<unsigned char>(input[position++]);
                if (c == '"') return true;
                if (c == '\\') {
                    if (position >= input.size()) return Fail("unterminated escape");
                    char escape = input[position++];
                    switch (escape) {
                        case '"': output.push_back('"'); break;
                        case '\\': output.push_back('\\'); break;
                        case '/': output.push_back('/'); break;
                        case 'b': output.push_back('\b'); break;
                        case 'f': output.push_back('\f'); break;
                        case 'n': output.push_back('\n'); break;
                        case 'r': output.push_back('\r'); break;
                        case 't': output.push_back('\t'); break;
                        case 'u': {
                            uint32_t code = ParseHex4();
                            if (code >= 0xD800 && code <= 0xDBFF && position + 6 <= input.size() &&
                                input[position] == '\\' && input[position + 1] == 'u') {
                                position += 2;
                                uint32_t low = ParseHex4();
                                if (low >= 0xDC00 && low <= 0xDFFF) {
                                    code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                                } else {
                                    AppendUtf8(code, output);
                                    code = low;
                                }
                            }
                            AppendUtf8(code, output);
                            break;
                        }
                        default: return Fail("invalid escape sequence");
                    }
                } else {
                    output.push_back(static_cast<char>(c));
                }
            }
            return Fail("unterminated string");
        }

        uint32_t ParseHex4() {
            uint32_t value = 0;
            for (int i = 0; i < 4; ++i) {
                if (position >= input.size()) return 0;
                char c = input[position++];
                value <<= 4;
                if (c >= '0' && c <= '9') value += c - '0';
                else if (c >= 'a' && c <= 'f') value += c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') value += c - 'A' + 10;
            }
            return value;
        }

        static void AppendUtf8(uint32_t code, std::string& output) {
            if (code <= 0x7F) {
                output.push_back(static_cast<char>(code));
            } else if (code <= 0x7FF) {
                output.push_back(static_cast<char>(0xC0 | (code >> 6)));
                output.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else if (code <= 0xFFFF) {
                output.push_back(static_cast<char>(0xE0 | (code >> 12)));
                output.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
                output.push_back(static_cast<char>(0xF0 | (code >> 18)));
                output.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                output.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
        }

        bool ParseArray(Json& output, int depth) {
            ++position;
            output = Json::Array();
            SkipWhitespace();
            if (position < input.size() && input[position] == ']') {
                ++position;
                return true;
            }
            while (true) {
                Json item;
                if (!ParseValue(item, depth + 1)) return false;
                output.items.push_back(std::move(item));
                SkipWhitespace();
                if (position >= input.size()) return Fail("unterminated array");
                if (input[position] == ',') { ++position; continue; }
                if (input[position] == ']') { ++position; return true; }
                return Fail("expected ',' or ']'");
            }
        }

        bool ParseObject(Json& output, int depth) {
            ++position;
            output = Json::Object();
            SkipWhitespace();
            if (position < input.size() && input[position] == '}') {
                ++position;
                return true;
            }
            while (true) {
                SkipWhitespace();
                if (position >= input.size() || input[position] != '"') return Fail("expected object key");
                std::string key;
                if (!ParseString(key)) return false;
                SkipWhitespace();
                if (position >= input.size() || input[position] != ':') return Fail("expected ':'");
                ++position;
                Json value;
                if (!ParseValue(value, depth + 1)) return false;
                output.members.emplace_back(std::move(key), std::move(value));
                SkipWhitespace();
                if (position >= input.size()) return Fail("unterminated object");
                if (input[position] == ',') { ++position; continue; }
                if (input[position] == '}') { ++position; return true; }
                return Fail("expected ',' or '}'");
            }
        }

        bool ParseNumber(Json& output) {
            size_t start = position;
            if (input[position] == '-') ++position;
            while (position < input.size() && std::isdigit(static_cast<unsigned char>(input[position]))) ++position;
            if (position < input.size() && input[position] == '.') {
                ++position;
                while (position < input.size() && std::isdigit(static_cast<unsigned char>(input[position]))) ++position;
            }
            if (position < input.size() && (input[position] == 'e' || input[position] == 'E')) {
                ++position;
                if (position < input.size() && (input[position] == '+' || input[position] == '-')) ++position;
                while (position < input.size() && std::isdigit(static_cast<unsigned char>(input[position]))) ++position;
            }
            try {
                output.type = Type::Number;
                output.number = std::stod(input.substr(start, position - start));
                return true;
            } catch (...) {
                return Fail("invalid number");
            }
        }
    };
};

// ---------------------------------------------------------------------------
// Logging
// ---------------------------------------------------------------------------

class Logger {
public:
    explicit Logger(std::filesystem::path file) : file_(std::move(file)) {}

    void Info(const std::string& message) { Write("INFO", message); }
    void Warn(const std::string& message) { Write("WARN", message); }
    void Error(const std::string& message) { Write("ERROR", message); }

    std::vector<std::string> Tail(size_t count) const {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t start = ring_.size() > count ? ring_.size() - count : 0;
        return std::vector<std::string>(ring_.begin() + static_cast<ptrdiff_t>(start), ring_.end());
    }

private:
    void Write(const char* level, const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        std::string line = NowIso8601() + " [" + level + "] " + message;
        ring_.push_back(line);
        if (ring_.size() > 400) ring_.erase(ring_.begin(), ring_.begin() + 100);
        std::ofstream stream(file_, std::ios::app | std::ios::binary);
        if (stream) stream << line << "\n";
        if (level == std::string("ERROR")) std::cerr << line << "\n";
    }

    std::filesystem::path file_;
    mutable std::mutex mutex_;
    std::vector<std::string> ring_;
};

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

enum class Detail { Final = 0, Thinking = 1, Tools = 2, Code = 3, All = 4, Json = 5 };

static Detail ParseDetail(const std::string& value) {
    const std::string lower = ToLowerAscii(Trim(value));
    if (lower == "thinking" || lower == "reasoning" || lower == "thought") return Detail::Thinking;
    if (lower == "tools" || lower == "tool") return Detail::Tools;
    if (lower == "code" || lower == "full") return Detail::Code;
    if (lower == "all" || lower == "debug" || lower == "raw") return Detail::All;
    if (lower == "json") return Detail::Json;
    return Detail::Final;
}

static std::string DetailName(Detail detail) {
    switch (detail) {
        case Detail::Final: return "final";
        case Detail::Thinking: return "thinking";
        case Detail::Tools: return "tools";
        case Detail::Code: return "code";
        case Detail::All: return "all";
        case Detail::Json: return "json";
    }
    return "final";
}

struct PortMapping {
    std::string name;
    std::string listen_host = "127.0.0.1";
    int listen_port = 0;
    std::string target_host = "127.0.0.1";
    int target_port = 0;
    bool enabled = true;
};

struct Config {
    std::string server_host = "127.0.0.1";
    int server_port = 1145;
    std::string api_key;
    std::string workspace;
    std::string detail = "final";
    bool auto_start_server = true;
    bool allow_no_auth_on_lan = false;

    std::string upstream_base = "http://127.0.0.1:5001/v1";
    std::string upstream_key;
    std::string model = "qwen4-35b-express";
    double temperature = 0.2;
    int max_tokens = 4096;
    int max_steps = 8;
    int request_timeout_ms = 600000;
    int tool_timeout_ms = 120000;
    int max_tool_output = 65536;
    bool stream = true;
    bool allow_outside_workspace = false;

    std::string system_override;
    std::string system_append;
    std::string kobold_prefix;
    std::string kobold_suffix;
    std::string kobold_override;
    std::string codex_skill;
    std::string harness_path;
    std::string harness_args;
    std::string harness_profile = "headless";
    std::string harness_effort = "inherit";
    std::string harness_prompt_prefix;
    std::string harness_prompt_suffix;
    std::string caller_instructions;
    std::string backend = "harness";

    Json fields = Json::Object();
    Json model_fields = Json::Object();

    std::string kobold_exe;
    std::string kobold_config;
    std::string kobold_model;
    std::string kobold_args;
    std::string kobold_host = "127.0.0.1";
    int kobold_port = 5001;
    bool kobold_auto_start = false;
    bool stop_kobold_on_exit = false;

    std::vector<PortMapping> port_mappings;
    bool port_mappings_auto_start = true;

    std::string skills_dir = "skills";
    std::string plugins_dir = "plugins";
    std::string sessions_dir = "sessions";

    std::filesystem::path config_path;

    static Config Defaults() {
        Config config;
        config.workspace = PathToUtf8(std::filesystem::current_path());
        config.codex_skill = DefaultCodexSkill();
        return config;
    }

    static std::string DefaultCodexSkill() {
        return R"(---
name: local-agent
description: Use the local subordinate agent for small, concrete file, shell, inspection, and edit tasks.
---

# Local agent

Use the local agent when the task is small and concrete: inspect a file, run a
command, make a targeted edit, fetch a page, or summarize a directory. Do not
use it for architecture, planning, or tasks that need the full cloud agent.

## HTTP

POST `{{url}}/v1/chat/completions`

```json
{
  "model": "local-agent",
  "messages": [{"role": "user", "content": "List the files in the current directory."}],
  "stream": false
}
```

The local agent executes its own local tools. It returns the final answer in
`choices[0].message.content`. Set `X-Agent-Detail` to `final`, `thinking`,
`tools`, `code`, `all`, or `json`.

## CLI

```
{{cli}} ask --detail final "List the files in the current directory."
```

Keep the requested task narrow. Ask for `--detail final` unless you need the
local agent's reasoning or tool transcript.
)";
    }

    static Config Load(const std::filesystem::path& path) {
        Config config = Defaults();
        config.config_path = path;
        std::string text;
        if (!ReadFileUtf8(path, text) || text.empty()) return config;
        Json root;
        std::string error;
        if (!Json::Parse(text, root, error) || !root.IsObject()) return config;

        auto str = [&](const char* key, std::string& target) {
            const Json* value = root.Find(key);
            if (value && value->IsString()) target = value->string;
        };
        auto num = [&](const char* key, int& target) {
            const Json* value = root.Find(key);
            if (value && value->IsNumber()) target = static_cast<int>(value->number);
        };
        auto boolean = [&](const char* key, bool& target) {
            const Json* value = root.Find(key);
            if (value && value->type == Json::Type::Bool) target = value->boolean;
        };
        auto dbl = [&](const char* key, double& target) {
            const Json* value = root.Find(key);
            if (value && value->IsNumber()) target = value->number;
        };

        if (const Json* server = root.Find("server"); server && server->IsObject()) {
            const Json* value = server->Find("host"); if (value && value->IsString()) config.server_host = value->string;
            value = server->Find("port"); if (value && value->IsNumber()) config.server_port = static_cast<int>(value->number);
            value = server->Find("api_key"); if (value && value->IsString()) config.api_key = value->string;
            value = server->Find("allow_no_auth_on_lan"); if (value && value->type == Json::Type::Bool) config.allow_no_auth_on_lan = value->boolean;
        }
        if (const Json* h = root.Find("harness"); h && h->IsObject()) {
            config.harness_path = (*h)["path"].AsString();
            config.harness_args = (*h)["args"].AsString();
            config.harness_profile = (*h)["profile"].AsString("headless");
            config.harness_effort = (*h)["reasoning_effort"].AsString("inherit");
            config.harness_prompt_prefix = (*h)["prompt_prefix"].AsString();
            config.harness_prompt_suffix = (*h)["prompt_suffix"].AsString();
        }
        str("caller_instructions", config.caller_instructions);
        str("backend", config.backend);
        str("workspace", config.workspace);
        str("detail", config.detail);
        boolean("auto_start_server", config.auto_start_server);
        boolean("allow_outside_workspace", config.allow_outside_workspace);

        if (const Json* upstream = root.Find("upstream"); upstream && upstream->IsObject()) {
            const Json* value = upstream->Find("base_url"); if (value && value->IsString()) config.upstream_base = value->string;
            value = upstream->Find("api_key"); if (value && value->IsString()) config.upstream_key = value->string;
            value = upstream->Find("model"); if (value && value->IsString()) config.model = value->string;
            value = upstream->Find("temperature"); if (value && value->IsNumber()) config.temperature = value->number;
            value = upstream->Find("max_tokens"); if (value && value->IsNumber()) config.max_tokens = static_cast<int>(value->number);
            value = upstream->Find("max_steps"); if (value && value->IsNumber()) config.max_steps = static_cast<int>(value->number);
            value = upstream->Find("request_timeout_ms"); if (value && value->IsNumber()) config.request_timeout_ms = static_cast<int>(value->number);
            value = upstream->Find("tool_timeout_ms"); if (value && value->IsNumber()) config.tool_timeout_ms = static_cast<int>(value->number);
            value = upstream->Find("max_tool_output"); if (value && value->IsNumber()) config.max_tool_output = static_cast<int>(value->number);
            value = upstream->Find("stream"); if (value && value->type == Json::Type::Bool) config.stream = value->boolean;
        }

        if (const Json* prompts = root.Find("prompts"); prompts && prompts->IsObject()) {
            const Json* value = prompts->Find("system_override"); if (value && value->IsString()) config.system_override = value->string;
            value = prompts->Find("system_append"); if (value && value->IsString()) config.system_append = value->string;
            value = prompts->Find("kobold_prefix"); if (value && value->IsString()) config.kobold_prefix = value->string;
            value = prompts->Find("kobold_suffix"); if (value && value->IsString()) config.kobold_suffix = value->string;
            value = prompts->Find("kobold_override"); if (value && value->IsString()) config.kobold_override = value->string;
            value = prompts->Find("codex_skill"); if (value && value->IsString()) config.codex_skill = value->string;
        }

        if (const Json* fields = root.Find("fields"); fields && fields->IsObject()) config.fields = *fields;
        if (const Json* modelFields = root.Find("model_fields"); modelFields && modelFields->IsObject()) config.model_fields = *modelFields;

        if (const Json* kobold = root.Find("kobold"); kobold && kobold->IsObject()) {
            const Json* value = kobold->Find("exe"); if (value && value->IsString()) config.kobold_exe = value->string;
            value = kobold->Find("config"); if (value && value->IsString()) config.kobold_config = value->string;
            value = kobold->Find("model"); if (value && value->IsString()) config.kobold_model = value->string;
            value = kobold->Find("args"); if (value && value->IsString()) config.kobold_args = value->string;
            value = kobold->Find("host"); if (value && value->IsString()) config.kobold_host = value->string;
            value = kobold->Find("port"); if (value && value->IsNumber()) config.kobold_port = static_cast<int>(value->number);
            value = kobold->Find("auto_start"); if (value && value->type == Json::Type::Bool) config.kobold_auto_start = value->boolean;
            value = kobold->Find("stop_on_exit"); if (value && value->type == Json::Type::Bool) config.stop_kobold_on_exit = value->boolean;
        }

        if (const Json* mappings = root.Find("port_mappings"); mappings && mappings->IsArray()) {
            config.port_mappings.clear();
            for (const Json& item : mappings->items) {
                if (!item.IsObject()) continue;
                PortMapping mapping;
                const Json* value = item.Find("name"); if (value && value->IsString()) mapping.name = value->string;
                value = item.Find("listen_host"); if (value && value->IsString()) mapping.listen_host = value->string;
                value = item.Find("listen_port"); if (value && value->IsNumber()) mapping.listen_port = static_cast<int>(value->number);
                value = item.Find("target_host"); if (value && value->IsString()) mapping.target_host = value->string;
                value = item.Find("target_port"); if (value && value->IsNumber()) mapping.target_port = static_cast<int>(value->number);
                value = item.Find("enabled"); if (value && value->type == Json::Type::Bool) mapping.enabled = value->boolean;
                if (mapping.listen_port > 0 && mapping.target_port > 0) config.port_mappings.push_back(mapping);
            }
        }
        boolean("port_mappings_auto_start", config.port_mappings_auto_start);
        str("skills_dir", config.skills_dir);
        str("plugins_dir", config.plugins_dir);
        str("sessions_dir", config.sessions_dir);
        if (config.workspace.empty()) config.workspace = PathToUtf8(std::filesystem::current_path());
        if (config.detail.empty()) config.detail = "final";
        return config;
    }

    Json ToJson() const {
        Json root = Json::Object();
        Json server = Json::Object();
        server["host"] = server_host;
        server["port"] = server_port;
        server["api_key"] = api_key;
        server["allow_no_auth_on_lan"] = allow_no_auth_on_lan;
        root["server"] = server;

        Json harness = Json::Object();
        harness["path"] = harness_path; harness["args"] = harness_args;
        harness["profile"] = harness_profile; harness["reasoning_effort"] = harness_effort;
        harness["prompt_prefix"] = harness_prompt_prefix; harness["prompt_suffix"] = harness_prompt_suffix;
        root["harness"] = harness; root["backend"] = backend;
        root["caller_instructions"] = caller_instructions;
        root["workspace"] = workspace;
        root["detail"] = detail;
        root["auto_start_server"] = auto_start_server;
        root["allow_outside_workspace"] = allow_outside_workspace;

        Json upstream = Json::Object();
        upstream["base_url"] = upstream_base;
        upstream["api_key"] = upstream_key;
        upstream["model"] = model;
        upstream["temperature"] = temperature;
        upstream["max_tokens"] = max_tokens;
        upstream["max_steps"] = max_steps;
        upstream["request_timeout_ms"] = request_timeout_ms;
        upstream["tool_timeout_ms"] = tool_timeout_ms;
        upstream["max_tool_output"] = max_tool_output;
        upstream["stream"] = stream;
        root["upstream"] = upstream;

        Json prompts = Json::Object();
        prompts["system_override"] = system_override;
        prompts["system_append"] = system_append;
        prompts["kobold_prefix"] = kobold_prefix;
        prompts["kobold_suffix"] = kobold_suffix;
        prompts["kobold_override"] = kobold_override;
        prompts["codex_skill"] = codex_skill;
        root["prompts"] = prompts;

        root["fields"] = fields;
        root["model_fields"] = model_fields;

        Json kobold = Json::Object();
        kobold["exe"] = kobold_exe;
        kobold["config"] = kobold_config;
        kobold["model"] = kobold_model;
        kobold["args"] = kobold_args;
        kobold["host"] = kobold_host;
        kobold["port"] = kobold_port;
        kobold["auto_start"] = kobold_auto_start;
        kobold["stop_on_exit"] = stop_kobold_on_exit;
        root["kobold"] = kobold;

        Json mappings = Json::Array();
        for (const auto& mapping : port_mappings) {
            Json item = Json::Object();
            item["name"] = mapping.name;
            item["listen_host"] = mapping.listen_host;
            item["listen_port"] = mapping.listen_port;
            item["target_host"] = mapping.target_host;
            item["target_port"] = mapping.target_port;
            item["enabled"] = mapping.enabled;
            mappings.Push(item);
        }
        root["port_mappings"] = mappings;
        root["port_mappings_auto_start"] = port_mappings_auto_start;
        root["skills_dir"] = skills_dir;
        root["plugins_dir"] = plugins_dir;
        root["sessions_dir"] = sessions_dir;
        return root;
    }

    bool Save() const {
        if (config_path.empty()) return false;
        return WriteFileUtf8(config_path, ToJson().Dump(2) + "\n");
    }

    std::filesystem::path WorkspacePath() const {
        std::error_code ec;
        std::filesystem::path path = std::filesystem::path(Utf8ToWide(workspace));
        if (path.is_relative()) path = std::filesystem::current_path() / path;
        std::filesystem::create_directories(path, ec);
        return std::filesystem::weakly_canonical(path, ec);
    }

    std::filesystem::path SkillsPath() const {
        return ResolveRelative(ExeDir(), skills_dir);
    }

    std::filesystem::path PluginsPath() const {
        return ResolveRelative(ExeDir(), plugins_dir);
    }

    std::filesystem::path SessionsPath() const {
        return ResolveRelative(ExeDir(), sessions_dir);
    }
};

// ---------------------------------------------------------------------------
// Process execution
// ---------------------------------------------------------------------------

struct ExecResult {
    int exit_code = -1;
    std::string output;
    std::string error;
    bool timed_out = false;
    DWORD win32_error = 0;
};

static std::string Win32ErrorText(DWORD error) {
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                   reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring message = buffer ? buffer : L"";
    if (buffer) LocalFree(buffer);
    return WideToUtf8(message);
}

static ExecResult RunProcess(const std::wstring& commandLine,
                             const std::filesystem::path& cwd,
                             int timeoutMs,
                             const std::wstring& stdinText = L"",
                             const std::function<void(const std::string&)>& onOutput = {}) {
    ExecResult result;
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
    HANDLE inRead = nullptr, inWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &attributes, 0) ||
        !CreatePipe(&errRead, &errWrite, &attributes, 0) ||
        !CreatePipe(&inRead, &inWrite, &attributes, 0)) {
        result.win32_error = GetLastError();
        result.error = "CreatePipe failed: " + Win32ErrorText(result.win32_error);
        return result;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inRead;
    startup.hStdOutput = outWrite;
    startup.hStdError = errWrite;
    PROCESS_INFORMATION process{};

    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    std::wstring cwdText = cwd.empty() ? std::wstring() : cwd.wstring();
    DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED;
    BOOL created = CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE,
                                  flags, nullptr, cwdText.empty() ? nullptr : cwdText.c_str(),
                                  &startup, &process);
    if (!created) {
        result.win32_error = GetLastError();
        result.error = "CreateProcess failed: " + Win32ErrorText(result.win32_error);
        CloseHandle(outRead); CloseHandle(outWrite);
        CloseHandle(errRead); CloseHandle(errWrite);
        CloseHandle(inRead); CloseHandle(inWrite);
        if (job) CloseHandle(job);
        return result;
    }

    if (job) AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);

    CloseHandle(outWrite);
    CloseHandle(errWrite);
    CloseHandle(inRead);

    std::thread inputThread([&]() {
        std::string input = WideToUtf8(stdinText);
        size_t offset = 0;
        while (offset < input.size()) {
            DWORD written = 0;
            if (!WriteFile(inWrite, input.data() + offset,
                    static_cast<DWORD>(std::min<size_t>(65536, input.size()-offset)), &written, nullptr) || !written) break;
            offset += written;
        }
        CloseHandle(inWrite);
    });

    std::thread outThread([&]() {
        char buffer[8192];
        DWORD read = 0;
        while (ReadFile(outRead, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
            result.output.append(buffer, read);
            if (onOutput) { try { onOutput(std::string(buffer,read)); } catch (...) {} }

        }
    });
    std::thread errThread([&]() {
        char buffer[8192];
        DWORD read = 0;
        while (ReadFile(errRead, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
            result.error.append(buffer, read);

        }
    });

    const int64_t deadline = NowMs() + std::max(1, timeoutMs);
    DWORD wait;
    while ((wait = WaitForSingleObject(process.hProcess, 100)) == WAIT_TIMEOUT &&
           !g_stopRequested.load() && !g_harnessCancellation.load() && NowMs() < deadline) {}
    if (wait == WAIT_TIMEOUT) {
        result.timed_out = true;
        if (job) TerminateJobObject(job, 1);
        else TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, 5000);
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    result.exit_code = static_cast<int>(exitCode);

    if (job) { CloseHandle(job); job = nullptr; }
    inputThread.join();
    outThread.join();
    errThread.join();
    CloseHandle(outRead);
    CloseHandle(errRead);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (job) CloseHandle(job);
    return result;
}

static ExecResult RunShell(const std::string& command,
                           const std::filesystem::path& cwd,
                           int timeoutMs) {
    std::wstring wide = Utf8ToWide(command);
    return RunProcess(L"cmd.exe /d /s /c \"" + wide + L"\"", cwd, timeoutMs);
}

// ---------------------------------------------------------------------------
// HTTP client (WinHTTP)
// ---------------------------------------------------------------------------

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string raw;
    std::string error;
    std::wstring headers;
};

static HttpResponse HttpRequest(const std::string& method,
                                const std::string& url,
                                const std::vector<std::pair<std::string, std::string>>& headers,
                                const std::string& body,
                                int timeoutMs,
                                const std::function<void(const std::string&)>& onData = {}) {
    HttpResponse result;
    std::wstring wideUrl = Utf8ToWide(url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    wchar_t host[512] = {};
    wchar_t pathBuffer[8192] = {};
    wchar_t extraBuffer[4096] = {};
    components.lpszHostName = host;
    components.dwHostNameLength = static_cast<DWORD>(std::size(host));
    components.lpszUrlPath = pathBuffer;
    components.dwUrlPathLength = static_cast<DWORD>(std::size(pathBuffer));
    components.lpszExtraInfo = extraBuffer;
    components.dwExtraInfoLength = static_cast<DWORD>(std::size(extraBuffer));
    if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &components)) {
        result.error = "invalid URL: " + url;
        return result;
    }
    std::wstring hostName(host);
    std::wstring objectName(pathBuffer);
    objectName += extraBuffer;
    if (objectName.empty()) objectName = L"/";
    const bool secure = components.nScheme == INTERNET_SCHEME_HTTPS;

    HINTERNET session = WinHttpOpen(L"LocalAgent/1.0",
                                    WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        result.error = "WinHttpOpen failed: " + Win32ErrorText(GetLastError());
        return result;
    }
    int timeout = std::max(1000, timeoutMs);
    WinHttpSetTimeouts(session, std::min(timeout, 30000), std::min(timeout, 30000),
                       timeout, timeout);
    HINTERNET connection = WinHttpConnect(session, hostName.c_str(),
                                          components.nPort, 0);
    if (!connection) {
        result.error = "WinHttpConnect failed: " + Win32ErrorText(GetLastError());
        WinHttpCloseHandle(session);
        return result;
    }
    std::wstring wideMethod = Utf8ToWide(method);
    HINTERNET request = WinHttpOpenRequest(connection, wideMethod.c_str(),
                                           objectName.c_str(), nullptr,
                                           WINHTTP_NO_REFERER,
                                           WINHTTP_DEFAULT_ACCEPT_TYPES,
                                           secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request) {
        result.error = "WinHttpOpenRequest failed: " + Win32ErrorText(GetLastError());
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return result;
    }

    std::wstring headerText;
    for (const auto& header : headers) {
        headerText += Utf8ToWide(header.first + ": " + header.second) + L"\r\n";
    }
    BOOL sent = WinHttpSendRequest(request,
                                   headerText.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headerText.c_str(),
                                   headerText.empty() ? 0 : static_cast<DWORD>(-1L),
                                   body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
                                   static_cast<DWORD>(body.size()),
                                   static_cast<DWORD>(body.size()), 0);
    if (!sent) {
        result.error = "WinHttpSendRequest failed: " + Win32ErrorText(GetLastError());
    } else if (!WinHttpReceiveResponse(request, nullptr)) {
        result.error = "WinHttpReceiveResponse failed: " + Win32ErrorText(GetLastError());
    } else {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                            WINHTTP_NO_HEADER_INDEX);
        result.status = static_cast<int>(status);
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read)) break;
            chunk.resize(read);
            if (chunk.empty()) break;
            result.raw += chunk;
            if (result.raw.size() > 64 * 1024 * 1024) break;
            if (onData) onData(chunk);
        }
        if (!onData) result.body = result.raw;
    }

    WinHttpCloseHandle(request);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return result;
}

// ---------------------------------------------------------------------------
// SSE parser
// ---------------------------------------------------------------------------

class SseParser {
public:
    std::function<void(const std::string& event, const std::string& data)> onEvent;

    void Feed(const std::string& chunk) {
        buffer_ += chunk;
        size_t newline;
        while ((newline = buffer_.find('\n')) != std::string::npos) {
            std::string line = buffer_.substr(0, newline);
            buffer_.erase(0, newline + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            ProcessLine(line);
        }
    }

    void Flush() {
        if (!buffer_.empty()) {
            ProcessLine(buffer_);
            buffer_.clear();
        }
        Dispatch();
    }

private:
    void ProcessLine(const std::string& line) {
        if (line.empty()) {
            Dispatch();
            return;
        }
        if (line[0] == ':') return;
        if (StartsWith(line, "event:")) {
            event_ = Trim(line.substr(6));
        } else if (StartsWith(line, "data:")) {
            std::string data = line.substr(5);
            if (!data.empty() && data[0] == ' ') data.erase(0, 1);
            if (!data_.empty()) data_ += "\n";
            data_ += data;
        }
    }

    void Dispatch() {
        if (data_.empty() && event_.empty()) return;
        if (onEvent) onEvent(event_, data_);
        data_.clear();
        event_.clear();
    }

    std::string buffer_;
    std::string data_;
    std::string event_;
};

// ---------------------------------------------------------------------------
// Skills
// ---------------------------------------------------------------------------

struct Skill {
    std::string name;
    std::string description;
    std::string body;
    std::filesystem::path path;
};

class SkillStore {
public:
    explicit SkillStore(std::filesystem::path dir) : dir_(std::move(dir)) {}

    const std::filesystem::path& Dir() const { return dir_; }

    void Reload() {
        std::lock_guard<std::mutex> lock(mutex_);
        skills_.clear();
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        for (const auto& entry : std::filesystem::directory_iterator(dir_, ec)) {
            if (!entry.is_regular_file()) continue;
            if (ToLowerAscii(PathToUtf8(entry.path().extension())) != ".md") continue;
            std::string text;
            if (!ReadFileUtf8(entry.path(), text)) continue;
            Skill skill = Parse(text, PathToUtf8(entry.path().stem()));
            skill.path = entry.path();
            skills_[skill.name] = std::move(skill);
        }
    }

    std::vector<Skill> All() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Skill> output;
        for (const auto& entry : skills_) output.push_back(entry.second);
        std::sort(output.begin(), output.end(), [](const Skill& a, const Skill& b) {
            return a.name < b.name;
        });
        return output;
    }

    const Skill* Find(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = skills_.find(name);
        return it == skills_.end() ? nullptr : &it->second;
    }

    bool Save(const std::string& rawName, const std::string& description,
              const std::string& body, std::string& error) {
        const std::string name = SanitizeName(rawName);
        if (name.empty()) {
            error = "skill name must contain letters, digits, '-' or '_'";
            return false;
        }
        std::string text = "---\nname: " + name + "\ndescription: " +
                           EscapeFrontmatter(description) + "\n---\n\n" + body;
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        if (!WriteFileUtf8(dir_ / (name + ".md"), text)) {
            error = "could not write skill file";
            return false;
        }
        Reload();
        return true;
    }

    bool Remove(const std::string& name, std::string& error) {
        std::error_code ec;
        std::filesystem::path file = dir_ / (SanitizeName(name) + ".md");
        if (!std::filesystem::exists(file)) {
            error = "skill not found: " + name;
            return false;
        }
        std::filesystem::remove(file, ec);
        if (ec) {
            error = "could not delete skill: " + ec.message();
            return false;
        }
        Reload();
        return true;
    }

    std::string Catalog() const {
        auto list = All();
        if (list.empty()) return "(no skills installed)";
        std::string output;
        for (const auto& skill : list) {
            output += "- " + skill.name + ": " + skill.description + "\n";
        }
        return output;
    }

private:
    static std::string SanitizeName(std::string name) {
        name = Trim(name);
        std::string output;
        for (unsigned char c : name) {
            if (std::isalnum(c) || c == '-' || c == '_') output.push_back(static_cast<char>(c));
        }
        return output;
    }

    static std::string EscapeFrontmatter(std::string value) {
        value = ReplaceAll(value, "\r", " ");
        value = ReplaceAll(value, "\n", " ");
        return value;
    }

    static Skill Parse(const std::string& text, const std::string& fallbackName) {
        Skill skill;
        skill.name = fallbackName;
        std::string body = text;
        if (StartsWith(text, "---")) {
            size_t end = text.find("\n---", 3);
            if (end != std::string::npos) {
                std::string front = text.substr(3, end - 3);
                body = text.substr(end + 4);
                if (!body.empty() && body[0] == '\n') body.erase(0, 1);
                std::istringstream stream(front);
                std::string line;
                while (std::getline(stream, line)) {
                    line = Trim(line);
                    if (StartsWith(line, "name:")) {
                        skill.name = Trim(line.substr(5));
                    } else if (StartsWith(line, "description:")) {
                        skill.description = Trim(line.substr(12));
                    }
                }
            }
        }
        if (skill.name.empty()) skill.name = fallbackName;
        if (skill.description.empty()) skill.description = "(no description)";
        skill.body = body;
        return skill;
    }

    std::filesystem::path dir_;
    mutable std::mutex mutex_;
    std::map<std::string, Skill> skills_;
};

// ---------------------------------------------------------------------------
// Plugins
// ---------------------------------------------------------------------------

struct Plugin {
    std::string name;
    std::string description;
    Json parameters = Json::Object();
    std::string command;
    std::vector<std::string> args;
    bool shell = false;
    int timeout_ms = 120000;
    std::string cwd;
    std::filesystem::path manifest;
};

class PluginStore {
public:
    explicit PluginStore(std::filesystem::path dir) : dir_(std::move(dir)) {}

    const std::filesystem::path& Dir() const { return dir_; }

    void Reload() {
        std::lock_guard<std::mutex> lock(mutex_);
        plugins_.clear();
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        for (const auto& entry : std::filesystem::directory_iterator(dir_, ec)) {
            if (!entry.is_regular_file()) continue;
            if (ToLowerAscii(PathToUtf8(entry.path().extension())) != ".json") continue;
            std::string text;
            if (!ReadFileUtf8(entry.path(), text)) continue;
            Json root;
            std::string error;
            if (!Json::Parse(text, root, error) || !root.IsObject()) continue;
            Plugin plugin;
            plugin.name = root["name"].AsString(PathToUtf8(entry.path().stem()));
            plugin.description = root["description"].AsString("(no description)");
            plugin.command = root["command"].AsString();
            plugin.shell = root["shell"].AsBool(false);
            plugin.timeout_ms = static_cast<int>(root["timeout_ms"].AsNumber(120000));
            plugin.cwd = root["cwd"].AsString();
            if (const Json* params = root.Find("parameters"); params && params->IsObject()) {
                plugin.parameters = *params;
            } else {
                Json defaults = Json::Object();
                defaults["type"] = "object";
                defaults["properties"] = Json::Object();
                plugin.parameters = defaults;
            }
            if (const Json* args = root.Find("args"); args && args->IsArray()) {
                for (const auto& item : args->items) plugin.args.push_back(item.AsString());
            }
            if (plugin.name.empty() || plugin.command.empty()) continue;
            plugin.manifest = entry.path();
            plugins_[plugin.name] = std::move(plugin);
        }
    }

    std::vector<Plugin> All() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<Plugin> output;
        for (const auto& entry : plugins_) output.push_back(entry.second);
        std::sort(output.begin(), output.end(), [](const Plugin& a, const Plugin& b) {
            return a.name < b.name;
        });
        return output;
    }

    const Plugin* Find(const std::string& name) const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = plugins_.find(name);
        return it == plugins_.end() ? nullptr : &it->second;
    }

    bool Add(const std::filesystem::path& manifest, std::string& error) {
        std::string text;
        if (!ReadFileUtf8(manifest, text)) {
            error = "could not read plugin manifest";
            return false;
        }
        Json root;
        std::string parseError;
        if (!Json::Parse(text, root, parseError) || !root.IsObject()) {
            error = "invalid plugin JSON: " + parseError;
            return false;
        }
        const std::string name = root["name"].AsString(PathToUtf8(manifest.stem()));
        if (name.empty()) {
            error = "plugin manifest needs a name";
            return false;
        }
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        const std::filesystem::path destination = dir_ / (name + ".json");
        if (!WriteFileUtf8(destination, text)) {
            error = "could not copy plugin manifest";
            return false;
        }
        Reload();
        return true;
    }

    bool Remove(const std::string& name, std::string& error) {
        std::error_code ec;
        std::filesystem::path file = dir_ / (name + ".json");
        if (!std::filesystem::exists(file)) {
            error = "plugin not found: " + name;
            return false;
        }
        std::filesystem::remove(file, ec);
        if (ec) {
            error = "could not delete plugin: " + ec.message();
            return false;
        }
        Reload();
        return true;
    }

    std::string Catalog() const {
        auto list = All();
        if (list.empty()) return "(no plugins installed)";
        std::string output;
        for (const auto& plugin : list) {
            output += "- " + plugin.name + ": " + plugin.description + "\n";
        }
        return output;
    }

    ExecResult Execute(const Plugin& plugin, const Json& arguments,
                       const std::filesystem::path& workspace, int maxOutput) const {
        auto stringOf = [&](const Json& value) -> std::string {
            if (value.IsString()) return value.string;
            return value.Dump(-1);
        };
        auto substitute = [&](std::string text) {
            for (const auto& member : arguments.members) {
                text = ReplaceAll(text, "{{" + member.first + "}}", stringOf(member.second));
            }
            return text;
        };
        std::string command = plugin.command;
        std::vector<std::string> args;
        for (const auto& arg : plugin.args) args.push_back(substitute(arg));
        std::filesystem::path cwd = workspace;
        if (!plugin.cwd.empty()) cwd = ResolveRelative(workspace, plugin.cwd);
        ExecResult result;
        if (plugin.shell) {
            std::string line = substitute(command);
            for (const auto& arg : args) line += " " + arg;
            result = RunShell(line, cwd, plugin.timeout_ms);
        } else {
            std::wstring line = QuoteArg(Utf8ToWide(command));
            for (const auto& arg : args) line += L" " + QuoteArg(Utf8ToWide(arg));
            result = RunProcess(line, cwd, plugin.timeout_ms);
        }
        result.output = LimitText(result.output, static_cast<size_t>(maxOutput));
        result.error = LimitText(result.error, static_cast<size_t>(maxOutput));
        return result;
    }

private:
    std::filesystem::path dir_;
    mutable std::mutex mutex_;
    std::map<std::string, Plugin> plugins_;
};

// ---------------------------------------------------------------------------
// Local tools
// ---------------------------------------------------------------------------

struct ToolCall {
    std::string id;
    std::string name;
    std::string arguments;
};

struct ToolOutcome {
    bool ok = true;
    std::string content;
    std::string display;
};

static Json SchemaObject() {
    Json schema = Json::Object();
    schema["type"] = "object";
    schema["properties"] = Json::Object();
    schema["additionalProperties"] = false;
    return schema;
}

static Json Param(const std::string& type, const std::string& description) {
    Json value = Json::Object();
    value["type"] = type;
    value["description"] = description;
    return value;
}

static Json FunctionTool(const std::string& name, const std::string& description,
                         const Json& parameters) {
    Json tool = Json::Object();
    tool["type"] = "function";
    Json function = Json::Object();
    function["name"] = name;
    function["description"] = description;
    function["parameters"] = parameters;
    tool["function"] = function;
    return tool;
}

class ToolRegistry {
public:
    ToolRegistry(const Config& config, SkillStore& skills, PluginStore& plugins, Logger& logger)
        : config_(config), skills_(skills), plugins_(plugins), logger_(logger) {}

    Json Schemas() const {
        Json list = Json::Array();

        {
            Json params = SchemaObject();
            params["properties"]["command"] = Param("string", "Shell command to run in the workspace.");
            params["properties"]["timeout_ms"] = Param("integer", "Optional timeout in milliseconds.");
            params["required"] = Json::Array();
            params["required"].Push("command");
            list.Push(FunctionTool("shell",
                "Run a shell command (cmd.exe) in the workspace and return stdout/stderr.",
                params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["path"] = Param("string", "File path, relative to the workspace or absolute.");
            params["properties"]["max_bytes"] = Param("integer", "Maximum bytes to read.");
            params["required"] = Json::Array();
            params["required"].Push("path");
            list.Push(FunctionTool("read_file", "Read a UTF-8/text file from the workspace.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["path"] = Param("string", "File path.");
            params["properties"]["content"] = Param("string", "Complete file content to write.");
            params["required"] = Json::Array();
            params["required"].Push("path");
            params["required"].Push("content");
            list.Push(FunctionTool("write_file", "Create or overwrite a file with the given content.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["path"] = Param("string", "File path.");
            params["properties"]["old_string"] = Param("string", "Exact text to replace.");
            params["properties"]["new_string"] = Param("string", "Replacement text.");
            params["properties"]["replace_all"] = Param("boolean", "Replace every occurrence.");
            params["required"] = Json::Array();
            params["required"].Push("path");
            params["required"].Push("old_string");
            params["required"].Push("new_string");
            list.Push(FunctionTool("edit_file", "Replace exact text in a file. Prefer this over rewriting a large file.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["path"] = Param("string", "Directory path, default workspace root.");
            list.Push(FunctionTool("list_dir", "List immediate files and directories with sizes.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["pattern"] = Param("string", "Glob such as **/*.cpp or src/*.h.");
            params["properties"]["path"] = Param("string", "Directory to search from.");
            params["required"] = Json::Array();
            params["required"].Push("pattern");
            list.Push(FunctionTool("glob", "Find files by glob pattern.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["pattern"] = Param("string", "Regular expression or literal text.");
            params["properties"]["path"] = Param("string", "File or directory to search.");
            params["properties"]["max_results"] = Param("integer", "Maximum matching lines.");
            params["required"] = Json::Array();
            params["required"].Push("pattern");
            list.Push(FunctionTool("grep", "Search text files and return matching lines.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["url"] = Param("string", "HTTP(S) URL.");
            params["properties"]["method"] = Param("string", "HTTP method, default GET.");
            params["properties"]["body"] = Param("string", "Optional request body.");
            params["required"] = Json::Array();
            params["required"].Push("url");
            list.Push(FunctionTool("fetch_url", "Fetch an HTTP(S) URL and return status plus text.", params));
        }
        {
            Json params = SchemaObject();
            params["properties"]["name"] = Param("string", "Exact skill name.");
            params["required"] = Json::Array();
            params["required"].Push("name");
            list.Push(FunctionTool("skill", "Load the full instructions for one installed skill.", params));
        }

        for (const auto& plugin : plugins_.All()) {
            list.Push(FunctionTool(plugin.name, plugin.description, plugin.parameters));
        }
        return list;
    }

    ToolOutcome Execute(const ToolCall& call) const {
        Json arguments;
        std::string parseError;
        if (!call.arguments.empty()) {
            if (!Json::Parse(call.arguments, arguments, parseError) || !arguments.IsObject()) {
                return {false, "ERROR: invalid tool arguments JSON: " + parseError, "invalid arguments"};
            }
        }
        if (!arguments.IsObject()) arguments = Json::Object();

        try {
            if (call.name == "shell") return Shell(arguments);
            if (call.name == "read_file") return ReadFile(arguments);
            if (call.name == "write_file") return WriteFile(arguments);
            if (call.name == "edit_file") return EditFile(arguments);
            if (call.name == "list_dir") return ListDir(arguments);
            if (call.name == "glob") return Glob(arguments);
            if (call.name == "grep") return Grep(arguments);
            if (call.name == "fetch_url") return FetchUrl(arguments);
            if (call.name == "skill") return SkillTool(arguments);
            if (const Plugin* plugin = plugins_.Find(call.name)) return PluginTool(*plugin, arguments);
            return {false, "ERROR: unknown tool: " + call.name, "unknown tool"};
        } catch (const std::exception& error) {
            return {false, std::string("ERROR: ") + error.what(), error.what()};
        }
    }

private:
    std::filesystem::path Resolve(const std::string& value) const {
        if (value.empty()) return config_.WorkspacePath();
        std::filesystem::path path(Utf8ToWide(value));
        if (path.is_relative()) path = config_.WorkspacePath() / path;
        std::error_code ec;
        path = std::filesystem::weakly_canonical(path, ec);
        if (!config_.allow_outside_workspace) {
            std::wstring workspace = config_.WorkspacePath().wstring();
            std::wstring candidate = path.wstring();
            std::transform(workspace.begin(), workspace.end(), workspace.begin(), ::towlower);
            std::transform(candidate.begin(), candidate.end(), candidate.begin(), ::towlower);
            if (candidate != workspace &&
                (candidate.size() <= workspace.size() || candidate.compare(0, workspace.size(), workspace) != 0 ||
                 (candidate[workspace.size()] != L'\\' && candidate[workspace.size()] != L'/'))) {
                throw std::runtime_error("path is outside the workspace: " + value);
            }
        }
        return path;
    }

    ToolOutcome Shell(const Json& arguments) const {
        const std::string command = arguments["command"].AsString();
        if (command.empty()) return {false, "ERROR: command is required", ""};
        int timeout = static_cast<int>(arguments["timeout_ms"].AsNumber(config_.tool_timeout_ms));
        ExecResult result = RunShell(command, config_.WorkspacePath(), timeout);
        std::string text;
        if (!result.output.empty()) text += result.output;
        if (!result.error.empty()) {
            if (!text.empty()) text += "\n";
            text += "[stderr]\n" + result.error;
        }
        if (result.timed_out) text += "\n[timeout after " + std::to_string(timeout) + " ms]";
        if (result.exit_code != 0) text += "\n[exit code " + std::to_string(result.exit_code) + "]";
        if (text.empty()) text = "(no output)";
        text = LimitText(text, static_cast<size_t>(config_.max_tool_output));
        return {result.exit_code == 0 && !result.timed_out, text,
                "exit=" + std::to_string(result.exit_code)};
    }

    ToolOutcome ReadFile(const Json& arguments) const {
        std::filesystem::path path = Resolve(arguments["path"].AsString());
        int maxBytes = static_cast<int>(arguments["max_bytes"].AsNumber(config_.max_tool_output));
        std::ifstream stream(path, std::ios::binary);
        if (!stream) return {false, "ERROR: cannot read " + PathToUtf8(path), "read failed"};
        std::string data;
        data.resize(static_cast<size_t>(std::max(1, maxBytes)));
        stream.read(data.data(), static_cast<std::streamsize>(data.size()));
        data.resize(static_cast<size_t>(stream.gcount()));
        return {true, data, std::to_string(data.size()) + " bytes"};
    }

    ToolOutcome WriteFile(const Json& arguments) const {
        std::filesystem::path path = Resolve(arguments["path"].AsString());
        std::string content = arguments["content"].AsString();
        if (!WriteFileUtf8(path, content)) {
            return {false, "ERROR: cannot write " + PathToUtf8(path), "write failed"};
        }
        return {true, "wrote " + std::to_string(content.size()) + " bytes to " + PathToUtf8(path),
                PathToUtf8(path)};
    }

    ToolOutcome EditFile(const Json& arguments) const {
        std::filesystem::path path = Resolve(arguments["path"].AsString());
        std::string oldText = arguments["old_string"].AsString();
        std::string newText = arguments["new_string"].AsString();
        if (oldText.empty()) return {false, "ERROR: old_string is empty", ""};
        std::string content;
        if (!ReadFileUtf8(path, content)) {
            return {false, "ERROR: cannot read " + PathToUtf8(path), "read failed"};
        }
        const bool replaceAll = arguments["replace_all"].AsBool(false);
        size_t position = content.find(oldText);
        if (position == std::string::npos) return {false, "ERROR: old_string not found", "not found"};
        int count = 0;
        while (position != std::string::npos) {
            content.replace(position, oldText.size(), newText);
            ++count;
            if (!replaceAll) break;
            position = content.find(oldText, position + newText.size());
        }
        if (!WriteFileUtf8(path, content)) {
            return {false, "ERROR: cannot write " + PathToUtf8(path), "write failed"};
        }
        return {true, "replaced " + std::to_string(count) + " occurrence(s) in " + PathToUtf8(path),
                std::to_string(count) + " replacements"};
    }

    ToolOutcome ListDir(const Json& arguments) const {
        std::filesystem::path path = Resolve(arguments["path"].AsString());
        std::error_code ec;
        if (!std::filesystem::is_directory(path, ec)) {
            return {false, "ERROR: not a directory: " + PathToUtf8(path), ""};
        }
        std::vector<std::pair<std::string, std::string>> entries;
        for (const auto& entry : std::filesystem::directory_iterator(path, ec)) {
            std::error_code sizeError;
            std::string name = PathToUtf8(entry.path().filename());
            if (entry.is_directory()) {
                entries.emplace_back("D", name);
            } else {
                auto size = std::filesystem::file_size(entry.path(), sizeError);
                entries.emplace_back("F", name + "  " + (sizeError ? "?" : std::to_string(size)));
            }
        }
        std::sort(entries.begin(), entries.end());
        std::string output;
        for (const auto& entry : entries) {
            output += entry.first + "  " + entry.second + "\n";
        }
        if (output.empty()) output = "(empty directory)";
        return {true, LimitText(output, static_cast<size_t>(config_.max_tool_output)), ""};
    }

    ToolOutcome Glob(const Json& arguments) const {
        const std::string pattern = arguments["pattern"].AsString();
        if (pattern.empty()) return {false, "ERROR: pattern is required", ""};
        std::filesystem::path root = Resolve(arguments["path"].AsString());
        std::string regexText;
        for (size_t i = 0; i < pattern.size(); ++i) {
            char c = pattern[i];
            if (c == '*') {
                if (i + 1 < pattern.size() && pattern[i + 1] == '*') {
                    regexText += ".*";
                    ++i;
                } else {
                    regexText += "[^/\\\\]*";
                }
            } else if (c == '?') {
                regexText += "[^/\\\\]";
            } else if (std::strchr(".^$+()[]{}|\\", c)) {
                regexText += '\\';
                regexText += c;
            } else {
                regexText += c;
            }
        }
        std::regex expression(regexText, std::regex::icase);
        std::string output;
        int count = 0;
        std::error_code ec;
        const bool recursive = pattern.find("**") != std::string::npos || pattern.find('/') != std::string::npos;
        if (recursive) {
            for (auto it = std::filesystem::recursive_directory_iterator(root, ec);
                 it != std::filesystem::recursive_directory_iterator(); ++it) {
                if (it->is_directory()) {
                    const std::string name = PathToUtf8(it->path().filename());
                    if (name == ".git" || name == "node_modules") it.disable_recursion_pending();
                    continue;
                }
                std::string relative = PathToUtf8(std::filesystem::relative(it->path(), root));
                std::replace(relative.begin(), relative.end(), '\\', '/');
                std::string filename = PathToUtf8(it->path().filename());
                if (std::regex_match(relative, expression) || std::regex_match(filename, expression)) {
                    output += PathToUtf8(it->path()) + "\n";
                    if (++count >= 500) break;
                }
            }
        } else {
            for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
                std::string filename = PathToUtf8(entry.path().filename());
                if (std::regex_match(filename, expression)) {
                    output += PathToUtf8(entry.path()) + "\n";
                    if (++count >= 500) break;
                }
            }
        }
        if (output.empty()) output = "(no matches)";
        return {true, output, std::to_string(count) + " matches"};
    }

    ToolOutcome Grep(const Json& arguments) const {
        const std::string pattern = arguments["pattern"].AsString();
        if (pattern.empty()) return {false, "ERROR: pattern is required", ""};
        std::filesystem::path path = Resolve(arguments["path"].AsString());
        int maxResults = static_cast<int>(arguments["max_results"].AsNumber(100));
        std::regex expression;
        try {
            expression = std::regex(pattern, std::regex::icase);
        } catch (...) {
            return {false, "ERROR: invalid regular expression", ""};
        }
        std::string output;
        int count = 0;
        auto searchFile = [&](const std::filesystem::path& file) {
            std::error_code sizeError;
            auto size = std::filesystem::file_size(file, sizeError);
            if (sizeError || size > 4 * 1024 * 1024) return;
            std::string text;
            if (!ReadFileUtf8(file, text)) return;
            if (text.find('\0') != std::string::npos) return;
            std::istringstream stream(text);
            std::string line;
            int lineNumber = 0;
            while (std::getline(stream, line) && count < maxResults) {
                ++lineNumber;
                if (std::regex_search(line, expression)) {
                    output += PathToUtf8(file) + ":" + std::to_string(lineNumber) + ": " +
                              LimitText(line, 400) + "\n";
                    ++count;
                }
            }
        };
        if (std::filesystem::is_directory(path)) {
            std::error_code ec;
            for (auto it = std::filesystem::recursive_directory_iterator(path, ec);
                 it != std::filesystem::recursive_directory_iterator() && count < maxResults; ++it) {
                if (it->is_directory()) {
                    const std::string name = PathToUtf8(it->path().filename());
                    if (name == ".git" || name == "node_modules") it.disable_recursion_pending();
                    continue;
                }
                searchFile(it->path());
            }
        } else {
            searchFile(path);
        }
        if (output.empty()) output = "(no matches)";
        return {true, output, std::to_string(count) + " matches"};
    }

    ToolOutcome FetchUrl(const Json& arguments) const {
        const std::string url = arguments["url"].AsString();
        if (!StartsWith(url, "http://") && !StartsWith(url, "https://")) {
            return {false, "ERROR: only http(s) URLs are supported", ""};
        }
        const std::string method = arguments["method"].AsString("GET");
        HttpResponse response = HttpRequest(method, url, {}, arguments["body"].AsString(),
                                            config_.request_timeout_ms);
        if (!response.error.empty()) return {false, "ERROR: " + response.error, ""};
        std::string text = "HTTP " + std::to_string(response.status) + "\n" +
                           LimitText(response.raw, static_cast<size_t>(config_.max_tool_output));
        return {response.status >= 200 && response.status < 400, text,
                "HTTP " + std::to_string(response.status)};
    }

    ToolOutcome SkillTool(const Json& arguments) const {
        const std::string name = arguments["name"].AsString();
        const Skill* skill = skills_.Find(name);
        if (!skill) return {false, "ERROR: skill not found: " + name, "not found"};
        return {true, skill->body, name};
    }

    ToolOutcome PluginTool(const Plugin& plugin, const Json& arguments) const {
        ExecResult result = plugins_.Execute(plugin, arguments, config_.WorkspacePath(),
                                             config_.max_tool_output);
        std::string text;
        if (!result.output.empty()) text += result.output;
        if (!result.error.empty()) {
            if (!text.empty()) text += "\n";
            text += "[stderr]\n" + result.error;
        }
        if (result.timed_out) text += "\n[timeout]";
        if (result.exit_code != 0) text += "\n[exit code " + std::to_string(result.exit_code) + "]";
        if (text.empty()) text = "(no output)";
        return {result.exit_code == 0 && !result.timed_out,
                LimitText(text, static_cast<size_t>(config_.max_tool_output)),
                "exit=" + std::to_string(result.exit_code)};
    }

    const Config& config_;
    SkillStore& skills_;
    PluginStore& plugins_;
    Logger& logger_;
};

// ---------------------------------------------------------------------------
// Sessions, agent loop, and detail records
// ---------------------------------------------------------------------------

struct ToolRecord {
    std::string id;
    std::string name;
    std::string arguments;
    std::string result;
    bool ok = true;
};

struct AgentEvent {
    enum class Type { Thinking, Content, ToolStart, ToolResult, Step, Error, Done };
    Type type = Type::Thinking;
    std::string text;
    std::string name;
    std::string arguments;
    std::string result;
    int step = 0;
    bool ok = true;
};

struct AgentRequest {
    Json userContent;
    std::string clientSystem;
    std::string session;
    Detail detail = Detail::Final;
    bool stream = true;
    std::string effort;
    std::string profile;
    std::string harnessArgs;
    Json files = Json::Array();
    Json outputFiles = Json::Array();
};

struct AgentResult {
    std::string final;
    std::string thinking;
    std::vector<ToolRecord> tools;
    std::string session;
    std::string error;
    Json usage = Json::Object();
    Json files = Json::Array();
    std::string rawRequest;
    std::string rawResponse;
    int steps = 0;
};

class SessionStore {
public:
    explicit SessionStore(std::filesystem::path dir) : dir_(std::move(dir)) {}

    std::vector<Json> Load(const std::string& rawId) {
        const std::string id = Sanitize(rawId);
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = memory_.find(id);
        if (it != memory_.end()) return it->second;
        std::string text;
        std::filesystem::path file = dir_ / (id + ".json");
        if (!ReadFileUtf8(file, text) || text.empty()) return {};
        Json root;
        std::string error;
        if (!Json::Parse(text, root, error) || !root.IsObject()) return {};
        std::vector<Json> messages;
        const Json* array = root.Find("messages");
        if (array && array->IsArray()) {
            for (const auto& item : array->items) {
                if (item.IsObject()) messages.push_back(item);
            }
        }
        memory_[id] = messages;
        return messages;
    }

    void Save(const std::string& rawId, const std::vector<Json>& messages) {
        const std::string id = Sanitize(rawId);
        std::lock_guard<std::mutex> lock(mutex_);
        memory_[id] = messages;
        Json root = Json::Object();
        Json array = Json::Array();
        for (const auto& message : messages) array.Push(message);
        root["messages"] = array;
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        WriteFileUtf8(dir_ / (id + ".json"), root.Dump(2) + "\n");
    }

    void Clear(const std::string& rawId) {
        const std::string id = Sanitize(rawId);
        std::lock_guard<std::mutex> lock(mutex_);
        memory_.erase(id);
        std::error_code ec;
        std::filesystem::remove(dir_ / (id + ".json"), ec);
    }

private:
    static std::string Sanitize(const std::string& id) {
        std::string output;
        for (unsigned char c : id) {
            if (std::isalnum(c) || c == '-' || c == '_') output.push_back(static_cast<char>(c));
        }
        return output.empty() ? "default" : output;
    }

    std::filesystem::path dir_;
    std::mutex mutex_;
    std::map<std::string, std::vector<Json>> memory_;
};

static std::string ContentText(const Json& content) {
    if (content.IsString()) return content.string;
    if (!content.IsArray()) return "";
    std::string output;
    for (const auto& item : content.items) {
        if (!item.IsObject()) continue;
        const std::string type = item["type"].AsString();
        if (type == "text" || type == "input_text" || type == "output_text") {
            output += item["text"].AsString();
        } else if (type == "image_url" || type == "input_image") {
            output += "[image]";
        } else if (type == "file" || type == "input_file") {
            output += "[file]";
        }
    }
    return output;
}

static void MergeUsage(Json& target, const Json& usage) {
    if (!usage.IsObject()) return;
    for (const auto& item : usage.members) {
        if (item.second.IsNumber()) {
            double current = target[item.first].AsNumber(0);
            target[item.first] = current + item.second.number;
        } else {
            target[item.first] = item.second;
        }
    }
}

static void ApplyFieldOverrides(Json& body, const Json& fields) {
    if (!fields.IsObject()) return;
    for (const auto& member : fields.members) {
        if (member.second.IsNull()) {
            for (auto it = body.members.begin(); it != body.members.end(); ++it) {
                if (it->first == member.first) {
                    body.members.erase(it);
                    break;
                }
            }
        } else {
            body[member.first] = member.second;
        }
    }
}

static AgentResult RunHarness(const Config&, const AgentRequest&, const std::function<void(const AgentEvent&)>&);

class Agent {
public:
    Agent(Config& config, SkillStore& skills, PluginStore& plugins, SessionStore& sessions, Logger& logger)
        : config_(config), skills_(skills), plugins_(plugins), sessions_(sessions),
          registry_(config, skills, plugins, logger), logger_(logger) {}

    void SetClientSystem(const std::string& system) { clientSystem_ = system; }
    ToolRegistry& Registry() { return registry_; }
    SkillStore& Skills() { return skills_; }
    PluginStore& Plugins() { return plugins_; }

    AgentResult Run(const AgentRequest& request,
                    const std::function<void(const AgentEvent&)>& onEvent) {
        if (config_.backend != "legacy") return RunHarness(config_, request, onEvent);
        AgentResult result;
        result.session = request.session.empty() ? RandomId("s-") : request.session;
        const Detail detail = request.detail;
        auto emit = [&](const AgentEvent& event) {
            if (onEvent) {
                try { onEvent(event); } catch (...) {}
            }
        };

        std::vector<Json> history = sessions_.Load(result.session);
        if (history.size() > 40) {
            history.erase(history.begin(), history.begin() + static_cast<ptrdiff_t>(history.size() - 40));
        }

        const std::string system = BuildSystemPrompt(request.clientSystem);
        Json messages = Json::Array();
        Json systemMessage = Json::Object();
        systemMessage["role"] = "system";
        systemMessage["content"] = system;
        messages.Push(systemMessage);
        for (const auto& message : history) messages.Push(message);

        Json userMessage = Json::Object();
        userMessage["role"] = "user";
        userMessage["content"] = request.userContent;
        messages.Push(userMessage);
        history.push_back(userMessage);

        std::vector<Json> requestBodies;
        std::string lastContent;

        for (int step = 0; step < std::max(1, config_.max_steps); ++step) {
            result.steps = step + 1;
            emit({AgentEvent::Type::Step, "", "", "", "", step + 1, true});
            Json body = BuildRequestBody(messages);
            const std::string requestText = body.Dump(-1);
            requestBodies.push_back(body);

            StepResult stepResult;
            std::string error;
            if (!CallUpstream(body, stepResult, error, emit)) {
                result.error = error;
                emit({AgentEvent::Type::Error, error, "", "", "", step + 1, false});
                break;
            }
            result.rawResponse += stepResult.rawResponse;
            MergeUsage(result.usage, stepResult.usage);

            result.thinking += stepResult.thinking;
            lastContent = stepResult.content;

            if (!stepResult.toolCalls.empty()) {
                Json assistant = Json::Object();
                assistant["role"] = "assistant";
                assistant["content"] = stepResult.content.empty() ? Json(nullptr) : Json(stepResult.content);
                Json calls = Json::Array();
                for (const auto& call : stepResult.toolCalls) {
                    Json item = Json::Object();
                    item["id"] = call.id;
                    item["type"] = "function";
                    Json function = Json::Object();
                    function["name"] = call.name;
                    function["arguments"] = call.arguments;
                    item["function"] = function;
                    calls.Push(item);
                }
                assistant["tool_calls"] = calls;
                messages.Push(assistant);
                history.push_back(assistant);

                for (const auto& call : stepResult.toolCalls) {
                    emit({AgentEvent::Type::ToolStart, "", call.name, call.arguments, "", step + 1, true});
                    ToolOutcome outcome = registry_.Execute(call);
                    Json toolMessage = Json::Object();
                    toolMessage["role"] = "tool";
                    toolMessage["tool_call_id"] = call.id;
                    toolMessage["content"] = outcome.content;
                    messages.Push(toolMessage);
                    history.push_back(toolMessage);
                    result.tools.push_back({call.id, call.name, call.arguments, outcome.content, outcome.ok});
                    emit({AgentEvent::Type::ToolResult, "", call.name, call.arguments, outcome.content,
                          step + 1, outcome.ok});
                }
                continue;
            }

            result.final = stepResult.content;
            Json assistant = Json::Object();
            assistant["role"] = "assistant";
            assistant["content"] = stepResult.content;
            messages.Push(assistant);
            history.push_back(assistant);
            break;
        }

        if (result.final.empty()) {
            if (!lastContent.empty()) result.final = lastContent;
            else if (!result.error.empty()) result.final = "ERROR: " + result.error;
            else result.final = "(no final answer)";
        }
        if (history.size() > 60) history.erase(history.begin(), history.begin() + static_cast<ptrdiff_t>(history.size() - 60));
        sessions_.Save(result.session, history);
        for (const auto& body : requestBodies) result.rawRequest += body.Dump(-1) + "\n";
        emit({AgentEvent::Type::Done, result.final, "", "", "", result.steps, result.error.empty()});
        (void)detail;
        return result;
    }

private:
    struct StepResult {
        std::string content;
        std::string thinking;
        std::vector<ToolCall> toolCalls;
        Json usage = Json::Object();
        std::string rawResponse;
        std::string finishReason;
    };

    std::string BaseSystemPrompt() const {
        std::string prompt = config_.system_override;
        if (prompt.empty()) {
            prompt =
                "You are Local Agent, a subordinate agent used by a stronger cloud agent.\n"
                "Your job is to handle small, concrete tasks: inspect files, run commands, make "
                "targeted edits, fetch a URL, or report a directory. Do not take over the whole "
                "project and do not write long essays.\n\n"
                "Rules:\n"
                "- Work inside the workspace unless the task explicitly needs otherwise.\n"
                "- Read the relevant file or list the directory before editing.\n"
                "- Prefer edit_file for targeted changes and write_file for new files.\n"
                "- Use shell for builds, tests, git status, and other short commands.\n"
                "- Never claim a result you did not verify. Report exact paths and commands.\n"
                "- Stop when the task is done. The final answer is for the calling agent, not a human.\n\n"
                "Workspace: {{workspace}}\n";
        }
        return prompt;
    }

    std::string BuildSystemPrompt(const std::string& callerSystem) const {
        std::string base = config_.kobold_override.empty() ? BaseSystemPrompt() : config_.kobold_override;
        if (!config_.kobold_prefix.empty()) base = config_.kobold_prefix + "\n" + base;
        if (!config_.kobold_suffix.empty()) base += "\n" + config_.kobold_suffix;

        std::string skills = skills_.Catalog();
        std::string plugins = plugins_.Catalog();
        std::string tools;
        for (const auto& tool : registry_.Schemas().items) {
            tools += "- " + tool["function"]["name"].AsString() + ": " +
                     tool["function"]["description"].AsString() + "\n";
        }
        base = ReplaceAll(base, "{{workspace}}", PathToUtf8(config_.WorkspacePath()));
        base = ReplaceAll(base, "{{skills}}", skills);
        base = ReplaceAll(base, "{{plugins}}", plugins);
        base = ReplaceAll(base, "{{tools}}", tools);
        base = ReplaceAll(base, "{{date}}", NowIso8601());

        base += "\n## Skills\n" + skills +
                "\nUse the `skill` tool to load a skill's full instructions before using it.\n";
        base += "\n## Installed plugins\n" + plugins + "\n";
        base += "\n## Tool guidance\n" + tools;
        if (!config_.system_append.empty()) {
            base += "\n## Additional instructions\n" + config_.system_append + "\n";
        }
        if (!callerSystem.empty()) {
            base += "\n## Instructions from the calling agent\n" + callerSystem + "\n";
        }
        return base;
    }

    Json BuildRequestBody(const Json& messages) const {
        Json body = Json::Object();
        body["model"] = config_.model;
        body["messages"] = messages;
        body["stream"] = config_.stream;
        body["temperature"] = config_.temperature;
        body["max_tokens"] = config_.max_tokens;
        body["tools"] = registry_.Schemas();
        body["tool_choice"] = "auto";
        if (config_.stream) {
            Json options = Json::Object();
            options["include_usage"] = true;
            body["stream_options"] = options;
        }
        ApplyFieldOverrides(body, config_.fields);
        const Json* modelFields = config_.model_fields.Find(config_.model);
        if (modelFields) ApplyFieldOverrides(body, *modelFields);
        return body;
    }

    static std::string NormalizeBase(std::string base) {
        base = Trim(base);
        while (!base.empty() && base.back() == '/') base.pop_back();
        if (!EndsWith(base, "/v1")) base += "/v1";
        return base;
    }

    bool CallUpstream(const Json& body, StepResult& result, std::string& error, const std::function<void(const AgentEvent&)>& emit) {
        std::string base = NormalizeBase(config_.upstream_base);
        const std::string url = base + "/chat/completions";
        std::vector<std::pair<std::string, std::string>> headers;
        headers.emplace_back("Content-Type", "application/json");
        headers.emplace_back("Accept", config_.stream ? "text/event-stream" : "application/json");
        if (!config_.upstream_key.empty()) {
            headers.emplace_back("Authorization", "Bearer " + config_.upstream_key);
        }
        if (!config_.model.empty()) headers.emplace_back("X-Local-Agent-Model", config_.model);

        SseParser parser;
        bool sawData = false;
        bool done = false;
        std::map<int, ToolCall> toolCalls;
        parser.onEvent = [&](const std::string&, const std::string& data) {
            if (data == "[DONE]") { done = true; return; }
            sawData = true;
            Json root;
            std::string parseError;
            if (!Json::Parse(data, root, parseError) || !root.IsObject()) return;
            if (const Json* usage = root.Find("usage"); usage && usage->IsObject()) {
                MergeUsage(result.usage, *usage);
            }
            const Json* choices = root.Find("choices");
            if (!choices || !choices->IsArray() || choices->items.empty()) return;
            const Json& choice = choices->items[0];
            const Json* delta = choice.Find("delta");
            if (!delta) delta = choice.Find("message");
            if (delta && delta->IsObject()) {
                const Json* content = delta->Find("content");
                if (content && content->IsString()) result.content += content->string;
                else if (content && content->IsArray()) result.content += ContentText(*content);
                const Json* thinking = delta->Find("reasoning_content");
                if (!thinking) thinking = delta->Find("reasoning");
                if (!thinking) thinking = delta->Find("thinking");
                if (thinking && thinking->IsString()) { result.thinking += thinking->string; emit({AgentEvent::Type::Thinking, thinking->string, "", "", "", 0, true}); }
                const Json* calls = delta->Find("tool_calls");
                if (calls && calls->IsArray()) {
                    for (const auto& item : calls->items) {
                        if (!item.IsObject()) continue;
                        int index = static_cast<int>(item["index"].AsNumber(0));
                        ToolCall& call = toolCalls[index];
                        if (item["id"].IsString() && !item["id"].string.empty()) call.id = item["id"].string;
                        const Json* function = item.Find("function");
                        if (function && function->IsObject()) {
                            if (function->Find("name") && function->Find("name")->IsString()) {
                                call.name = function->Find("name")->string;
                            }
                            const Json* arguments = function->Find("arguments");
                            if (arguments && arguments->IsString()) call.arguments += arguments->string;
                            else if (arguments && !arguments->IsNull()) call.arguments += arguments->Dump(-1);
                        }
                    }
                }
            }
            const Json* finish = choice.Find("finish_reason");
            if (finish && finish->IsString()) result.finishReason = finish->string;
            if (const Json* usage = root.Find("usage"); usage && usage->IsObject()) {
                MergeUsage(result.usage, *usage);
            }
        };

        HttpResponse response = HttpRequest("POST", url, headers, body.Dump(-1),
                                            config_.request_timeout_ms,
                                            config_.stream ? std::function<void(const std::string&)>(
                                                [&](const std::string& chunk) { parser.Feed(chunk); }) : nullptr);
        if (config_.stream) parser.Flush();
        result.rawResponse = response.raw;
        if (!response.error.empty()) {
            error = response.error;
            return false;
        }
        if (response.status >= 400) {
            error = "upstream HTTP " + std::to_string(response.status) + ": " +
                    LimitText(response.raw, 2000);
            return false;
        }
        if (!config_.stream || !sawData) {
            Json root;
            std::string parseError;
            if (Json::Parse(response.raw, root, parseError) && root.IsObject()) {
                if (const Json* choices = root.Find("choices"); choices && choices->IsArray() && !choices->items.empty()) {
                    const Json& choice = choices->items[0];
                    const Json* message = choice.Find("message");
                    if (message && message->IsObject()) {
                        const Json* content = message->Find("content");
                        if (content && content->IsString()) result.content = content->string;
                        else if (content && content->IsArray()) result.content = ContentText(*content);
                        const Json* thinking = message->Find("reasoning_content");
                        if (!thinking) thinking = message->Find("reasoning");
                        if (thinking && thinking->IsString()) result.thinking = thinking->string;
                        const Json* calls = message->Find("tool_calls");
                        if (calls && calls->IsArray()) {
                            for (const auto& item : calls->items) {
                                if (!item.IsObject()) continue;
                                ToolCall call;
                                call.id = item["id"].AsString(RandomId("call_"));
                                const Json* function = item.Find("function");
                                if (function && function->IsObject()) {
                                    call.name = function->Find("name") ? function->Find("name")->AsString() : "";
                                    const Json* arguments = function->Find("arguments");
                                    call.arguments = arguments ? (arguments->IsString() ? arguments->string : arguments->Dump(-1)) : "{}";
                                }
                                result.toolCalls.push_back(call);
                            }
                        }
                    }
                }
                if (const Json* usage = root.Find("usage"); usage && usage->IsObject()) {
                    MergeUsage(result.usage, *usage);
                }
            } else {
                error = "upstream returned a non-JSON response: " + LimitText(response.raw, 1000);
                return false;
            }
        } else {
            for (const auto& entry : toolCalls) result.toolCalls.push_back(entry.second);
        }
        if (done || response.status == 200) return true;
        return true;
    }

    Config& config_;
    SkillStore& skills_;
    PluginStore& plugins_;
    SessionStore& sessions_;
    ToolRegistry registry_;
    Logger& logger_;
    std::string clientSystem_;
};

// ---------------------------------------------------------------------------
// TCP helpers, port mapping, KoboldCpp supervisor
// ---------------------------------------------------------------------------

static bool SendAll(SOCKET socket, const char* data, size_t size) {
    size_t sent = 0;
    while (sent < size) {
        int chunk = send(socket, data + sent, static_cast<int>(std::min<size_t>(size - sent, 1 << 20)), 0);
        if (chunk <= 0) return false;
        sent += static_cast<size_t>(chunk);
    }
    return true;
}

static bool TcpPortOpen(const std::string& host, int port, int timeoutMs = 1200) {
    if (port <= 0) return false;
    std::string connectHost = host;
    if (connectHost.empty() || connectHost == "0.0.0.0" || connectHost == "::" || connectHost == "*") {
        connectHost = "127.0.0.1";
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(connectHost.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0) {
        return false;
    }
    bool open = false;
    for (addrinfo* address = addresses; address && !open; address = address->ai_next) {
        SOCKET socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (socket == INVALID_SOCKET) continue;
        u_long nonBlocking = 1;
        ioctlsocket(socket, FIONBIO, &nonBlocking);
        int result = connect(socket, address->ai_addr, static_cast<int>(address->ai_addrlen));
        if (result == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set writeSet;
            FD_ZERO(&writeSet);
            FD_SET(socket, &writeSet);
            timeval timeout{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
            if (select(0, nullptr, &writeSet, nullptr, &timeout) > 0) {
                int error = 0;
                int length = sizeof(error);
                getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
                open = error == 0;
            }
        } else if (result == 0) {
            open = true;
        }
        closesocket(socket);
    }
    freeaddrinfo(addresses);
    return open;
}

static SOCKET ConnectTcp(const std::string& host, int port) {
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &addresses) != 0) {
        return INVALID_SOCKET;
    }
    SOCKET result = INVALID_SOCKET;
    for (addrinfo* address = addresses; address; address = address->ai_next) {
        SOCKET socket = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (socket == INVALID_SOCKET) continue;
        if (connect(socket, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0) {
            result = socket;
            break;
        }
        closesocket(socket);
    }
    freeaddrinfo(addresses);
    return result;
}

static DWORD FindListenerPid(int port) {
    DWORD size = 0;
    if (GetExtendedTcpTable(nullptr, &size, FALSE, AF_INET,
                            TCP_TABLE_OWNER_PID_LISTENER, 0) != ERROR_INSUFFICIENT_BUFFER) {
        return 0;
    }
    std::vector<unsigned char> buffer(size);
    auto* table = reinterpret_cast<PMIB_TCPTABLE_OWNER_PID>(buffer.data());
    if (GetExtendedTcpTable(table, &size, FALSE, AF_INET,
                            TCP_TABLE_OWNER_PID_LISTENER, 0) != NO_ERROR) {
        return 0;
    }
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        if (ntohs(static_cast<u_short>(table->table[i].dwLocalPort)) == port) {
            return table->table[i].dwOwningPid;
        }
    }
    return 0;
}

class PortMapper {
public:
    explicit PortMapper(const Config& config) : config_(config) {}

    struct Runtime {
        PortMapping mapping;
        SOCKET listener = INVALID_SOCKET;
        std::thread thread;
        std::atomic<bool> running{false};
        std::string error;
    };

    bool StartAll(std::string& error) {
        StopAll();
        std::lock_guard<std::mutex> lock(mutex_);
        runtimes_.clear();
        int started = 0;
        for (const auto& mapping : config_.port_mappings) {
            if (!mapping.enabled) continue;
            auto runtime = std::make_unique<Runtime>();
            runtime->mapping = mapping;
            std::string bindError;
            if (!StartOne(*runtime, bindError)) {
                error += mapping.name + ": " + bindError + "\n";
                continue;
            }
            runtimes_.push_back(std::move(runtime));
            ++started;
        }
        if (started == 0 && !config_.port_mappings.empty() && error.empty()) {
            error = "no enabled port mappings";
        }
        return error.empty();
    }

    void StopAll() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto& runtime : runtimes_) {
            runtime->running = false;
            if (runtime->listener != INVALID_SOCKET) {
                closesocket(runtime->listener);
                runtime->listener = INVALID_SOCKET;
            }
        }
        for (auto& runtime : runtimes_) {
            if (runtime->thread.joinable()) runtime->thread.join();
        }
        {
            std::lock_guard<std::mutex> clientsLock(clients_mutex_);
            for (SOCKET socket : clients_) {
                shutdown(socket, SD_BOTH);
                closesocket(socket);
            }
            clients_.clear();
        }
        runtimes_.clear();
    }

    Json Status() const {
        std::lock_guard<std::mutex> lock(mutex_);
        Json list = Json::Array();
        for (const auto& runtime : runtimes_) {
            Json item = Json::Object();
            item["name"] = runtime->mapping.name;
            item["listen"] = runtime->mapping.listen_host + ":" + std::to_string(runtime->mapping.listen_port);
            item["target"] = runtime->mapping.target_host + ":" + std::to_string(runtime->mapping.target_port);
            item["running"] = runtime->running.load();
            item["error"] = runtime->error;
            list.Push(item);
        }
        return list;
    }

private:
    bool StartOne(Runtime& runtime, std::string& error) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;
        addrinfo* addresses = nullptr;
        if (getaddrinfo(runtime.mapping.listen_host.c_str(),
                        std::to_string(runtime.mapping.listen_port).c_str(),
                        &hints, &addresses) != 0) {
            error = "cannot resolve listen address";
            return false;
        }
        SOCKET listener = INVALID_SOCKET;
        for (addrinfo* address = addresses; address; address = address->ai_next) {
            listener = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (listener == INVALID_SOCKET) continue;
            BOOL reuse = TRUE;
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&reuse), sizeof(reuse));
            if (bind(listener, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0 &&
                listen(listener, SOMAXCONN) == 0) {
                break;
            }
            closesocket(listener);
            listener = INVALID_SOCKET;
        }
        freeaddrinfo(addresses);
        if (listener == INVALID_SOCKET) {
            error = "bind/listen failed on " + runtime.mapping.listen_host + ":" +
                    std::to_string(runtime.mapping.listen_port);
            return false;
        }
        runtime.listener = listener;
        runtime.running = true;
        Runtime* pointer = &runtime;
        runtime.thread = std::thread([this, pointer]() { AcceptLoop(*pointer); });
        return true;
    }

    void AcceptLoop(Runtime& runtime) {
        while (runtime.running.load()) {
            sockaddr_storage address{};
            int length = sizeof(address);
            SOCKET client = accept(runtime.listener, reinterpret_cast<sockaddr*>(&address), &length);
            if (client == INVALID_SOCKET) {
                if (!runtime.running.load()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            {
                std::lock_guard<std::mutex> lock(clients_mutex_);
                clients_.insert(client);
            }
            std::thread([this, &runtime, client]() {
                HandleClient(runtime.mapping, client);
                std::lock_guard<std::mutex> lock(clients_mutex_);
                clients_.erase(client);
            }).detach();
        }
    }

    void HandleClient(const PortMapping& mapping, SOCKET client) {
        SOCKET target = ConnectTcp(mapping.target_host, mapping.target_port);
        if (target == INVALID_SOCKET) {
            closesocket(client);
            return;
        }
        std::atomic<bool> closed{false};
        auto relay = [&](SOCKET from, SOCKET to) {
            char buffer[16384];
            while (!closed.load()) {
                int received = recv(from, buffer, sizeof(buffer), 0);
                if (received <= 0) break;
                if (!SendAll(to, buffer, static_cast<size_t>(received))) break;
            }
            closed = true;
            shutdown(client, SD_BOTH);
            shutdown(target, SD_BOTH);
        };
        std::thread forward(relay, client, target);
        std::thread backward(relay, target, client);
        forward.join();
        backward.join();
        closesocket(client);
        closesocket(target);
    }

    const Config& config_;
    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<Runtime>> runtimes_;
    mutable std::mutex clients_mutex_;
    std::set<SOCKET> clients_;
};

class KoboldManager {
public:
    KoboldManager(Config& config, Logger& logger)
        : config_(config), logger_(logger), log_path_(ExeDir() / "kobold.log") {}

    ~KoboldManager() {
        if (owned_ && config_.stop_kobold_on_exit) Stop();
    }

    std::string BaseUrl() const {
        std::string host = config_.kobold_host.empty() ? "127.0.0.1" : config_.kobold_host;
        if (host == "0.0.0.0" || host == "::" || host == "*") host = "127.0.0.1";
        if (host.find(':') != std::string::npos && host.front() != '[') host = "[" + host + "]";
        return "http://" + host + ":" + std::to_string(config_.kobold_port) + "/v1";
    }

    bool IsRunning() const {
        return TcpPortOpen(config_.kobold_host, config_.kobold_port, 500);
    }

    bool IsOwned() const {
        return owned_ && pid_ != 0;
    }

    DWORD Pid() const { return pid_; }

    bool PortOpen() const { return TcpPortOpen(config_.kobold_host, config_.kobold_port, 500); }

    bool Start(std::string& error, const std::atomic<int>* cancel = nullptr) {
        HANDLE launchMutex = CreateMutexW(nullptr, FALSE,
            (L"Local\\LocalAgentKoboldLaunch-" + std::to_wstring(config_.kobold_port)).c_str());
        DWORD lockResult = launchMutex ? WaitForSingleObject(launchMutex, 0) : WAIT_FAILED;
        if (lockResult != WAIT_OBJECT_0 && lockResult != WAIT_ABANDONED) {
            if (launchMutex) CloseHandle(launchMutex);
            error = "Kobold startup is already in progress"; return false;
        }
        auto releaseMutex = [](void* handle) { ReleaseMutex(handle); CloseHandle(handle); };
        std::unique_ptr<void, decltype(releaseMutex)> launchLock(launchMutex, releaseMutex);
        if (IsRunning()) {
            if (!IsOwned()) logger_.Info("KoboldCpp is already listening; leaving the external process alone");
            return true;
        }
        // A previous GUI may have detached while the model was still loading.
        // Reattach to that process rather than loading the model a second time.
        std::string persistedPid;
        if (ReadFileUtf8(ExeDir() / "kobold.pid", persistedPid)) {
            DWORD existing = 0;
            try { existing = static_cast<DWORD>(std::stoul(Trim(persistedPid))); } catch (...) {}
            HANDLE process = OpenManagedProcess(existing);
            if (process) {
                pid_ = existing; owned_ = true;
                return WaitForReady(process, error, cancel);
            }
        }
        if (config_.kobold_exe.empty()) {
            error = "KoboldCpp executable is not configured";
            return false;
        }
        if (!std::filesystem::exists(std::filesystem::path(Utf8ToWide(config_.kobold_exe)))) {
            error = "KoboldCpp executable not found: " + config_.kobold_exe;
            return false;
        }
        if (config_.kobold_config.empty() && config_.kobold_model.empty()) {
            error = "set a KoboldCpp .kcpps config file or a model path";
            return false;
        }

        std::wstring args;
        std::string extra = config_.kobold_args;
        auto hasArg = [&](const std::string& name) {
            return extra.find(name) != std::string::npos;
        };
        if (!hasArg("--host")) args += L" --host " + QuoteArg(Utf8ToWide(config_.kobold_host));
        if (!hasArg("--port")) args += L" --port " + std::to_wstring(config_.kobold_port);
        if (!config_.kobold_config.empty()) {
            if (!hasArg("--config")) args += L" --config " + QuoteArg(Utf8ToWide(config_.kobold_config));
        } else if (!config_.kobold_model.empty() && !hasArg("--model")) {
            args += L" " + QuoteArg(Utf8ToWide(config_.kobold_model));
        }
        if (!extra.empty()) args += L" " + Utf8ToWide(extra);

        std::wstring cwd = std::filesystem::path(Utf8ToWide(config_.kobold_exe)).parent_path().wstring();
        if (cwd.empty()) cwd = ExeDir().wstring();
        // Launch directly with file-backed output: no shell, pipe reader or job
        // keeps the agent coupled to the lifetime of the model process.
        std::filesystem::path temp = ExeDir() / "kobold-temp";
        std::error_code ec;
        std::filesystem::create_directories(temp, ec);
        if (ec) { error = "Cannot create Kobold temp directory: " + ec.message(); return false; }
        std::vector<wchar_t> environment;
        LPWCH inherited = GetEnvironmentStringsW();
        if (!inherited) { error = "Cannot read process environment"; return false; }
        for (const wchar_t* entry = inherited; *entry; entry += wcslen(entry) + 1) {
            if (_wcsnicmp(entry, L"TEMP=", 5) && _wcsnicmp(entry, L"TMP=", 4))
                environment.insert(environment.end(), entry, entry + wcslen(entry) + 1);
        }
        FreeEnvironmentStringsW(inherited);
        for (const auto& name : {L"TEMP=", L"TMP="}) {
            std::wstring value = std::wstring(name) + temp.wstring();
            environment.insert(environment.end(), value.begin(), value.end());
            environment.push_back(0);
        }
        environment.push_back(0);
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        HANDLE out = CreateFileW(log_path_.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE err = CreateFileW((ExeDir() / "kobold.err.log").c_str(), GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &security, OPEN_EXISTING, 0, nullptr);
        if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE || input == INVALID_HANDLE_VALUE) {
            if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
            if (err != INVALID_HANDLE_VALUE) CloseHandle(err);
            if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
            error = "Cannot open Kobold process logs"; return false;
        }
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdOutput = out;
        startup.StartupInfo.hStdError = err;
        startup.StartupInfo.hStdInput = input;
        SIZE_T attributeSize = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
        std::vector<unsigned char> attributes(attributeSize);
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        HANDLE handles[] = {out, err, input};
        bool initialized = InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &attributeSize);
        bool ready = initialized && UpdateProcThreadAttribute(startup.lpAttributeList, 0,
            PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr);
        std::wstring command = QuoteArg(Utf8ToWide(config_.kobold_exe)) + args;
        PROCESS_INFORMATION process{};
        BOOL launched = ready && CreateProcessW(Utf8ToWide(config_.kobold_exe).c_str(), command.data(),
            nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
            environment.data(), cwd.c_str(), &startup.StartupInfo, &process);
        DWORD launchError = GetLastError();
        if (initialized) DeleteProcThreadAttributeList(startup.lpAttributeList);
        CloseHandle(out); CloseHandle(err); CloseHandle(input);
        if (!launched) { error = "Kobold launch failed: " + Win32ErrorText(launchError); return false; }
        CloseHandle(process.hThread);
        pid_ = process.dwProcessId;
        owned_ = true;
        WriteFileUtf8(ExeDir() / "kobold.pid", std::to_string(pid_));
        return WaitForReady(process.hProcess, error, cancel);
    }

    bool WaitForReady(HANDLE process, std::string& error, const std::atomic<int>* cancel) {
        const int deadlineMs = 300000;
        const int64_t start = NowMs();
        while (NowMs() - start < deadlineMs) {
            if (cancel && cancel->load() != 0) {
                CloseHandle(process);
                if (cancel->load() == 2) { Detach(); return true; }
                Stop(); error = "Kobold startup cancelled"; return false;
            }
            if (PortOpen()) {
                CloseHandle(process);
                logger_.Info("KoboldCpp is listening at " + BaseUrl() + " pid=" + std::to_string(pid_));
                return true;
            }
            if (WaitForSingleObject(process, 100) == WAIT_OBJECT_0) {
                CloseHandle(process); Stop();
                error = "Kobold exited before listening; see kobold.log and kobold.err.log"; return false;
            }
        }
        CloseHandle(process);
        Stop();
        error = "KoboldCpp did not start listening at " + BaseUrl() + " (see kobold.log and kobold.err.log)";
        return false;
    }

    void Adopt(DWORD pid) { pid_ = pid; owned_ = pid != 0; }

    void Detach() {
        if (pid_ == 0) return;
        WriteFileUtf8(ExeDir() / "kobold.pid", std::to_string(pid_));
        logger_.Info("detached KoboldCpp pid=" + std::to_string(pid_));
        owned_ = false;
        pid_ = 0;
    }

    void Stop() {
        DWORD target = pid_;
        if (target == 0) {
            std::string pidText;
            if (ReadFileUtf8(ExeDir() / "kobold.pid", pidText)) {
                try { target = static_cast<DWORD>(std::stoul(Trim(pidText))); } catch (...) {}
            }
        }
        HANDLE targetProcess = OpenManagedProcess(target);
        if (targetProcess) {
            RunProcess(L"taskkill /PID " + std::to_wstring(target) + L" /T /F", ExeDir(), 15000);
            CloseHandle(targetProcess);
            logger_.Info("stopped KoboldCpp pid=" + std::to_string(target));
        }
        std::error_code ec;
        std::filesystem::remove(ExeDir() / "kobold.pid", ec);
        owned_ = false;
        pid_ = 0;
    }

    Json Status() {
        Json status = Json::Object();
        status["running"] = IsRunning();
        status["owned"] = IsOwned();
        status["pid"] = static_cast<int>(pid_);
        status["base_url"] = BaseUrl();
        status["config"] = config_.kobold_config;
        status["exe"] = config_.kobold_exe;
        status["log"] = LogTail(40);
        return status;
    }

    std::vector<std::string> Models() {
        HttpResponse response = HttpRequest("GET", BaseUrl() + "/models", {}, "", 5000);
        std::vector<std::string> models;
        if (response.status != 200) return models;
        Json root;
        std::string error;
        if (Json::Parse(response.raw, root, error) && root.IsObject()) {
            const Json* data = root.Find("data");
            if (data && data->IsArray()) {
                for (const auto& item : data->items) {
                    std::string id = item["id"].AsString();
                    if (!id.empty()) models.push_back(id);
                }
            }
        }
        return models;
    }

    std::string LogTail(size_t lines) {
        std::string text;
        std::ifstream file(log_path_, std::ios::binary | std::ios::ate);
        if (!file) return "";
        auto size = file.tellg();
        if (size < 0) return "";
        const auto length = std::min<std::streamoff>(static_cast<std::streamoff>(size), 256 * 1024);
        file.seekg(static_cast<std::streamoff>(size) - length);
        text.resize(static_cast<size_t>(length));
        file.read(text.data(), length);
        text.resize(static_cast<size_t>(file.gcount()));
        if (static_cast<std::streamoff>(size) > length) {
            auto newline = text.find('\n');
            if (newline != std::string::npos) text.erase(0, newline + 1);
        }
        std::vector<std::string> all = Split(text, '\n');
        size_t start = all.size() > lines ? all.size() - lines : 0;
        std::string output;
        for (size_t i = start; i < all.size(); ++i) output += all[i] + "\n";
        return output;
    }

    void AutoStart() {
        if (config_.kobold_auto_start && !IsRunning()) {
            std::string error;
            if (!Start(error)) logger_.Warn("KoboldCpp auto-start failed: " + error);
        }
    }

private:
    HANDLE OpenManagedProcess(DWORD pid) const {
        if (!pid || config_.kobold_exe.empty()) return nullptr;
        HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return nullptr;
        wchar_t path[32768]; DWORD length = static_cast<DWORD>(std::size(path));
        std::error_code ec;
        auto expected = std::filesystem::absolute(std::filesystem::path(Utf8ToWide(config_.kobold_exe)), ec).lexically_normal().wstring();
        bool matches = !ec && WaitForSingleObject(process, 0) == WAIT_TIMEOUT &&
            QueryFullProcessImageNameW(process, 0, path, &length) && _wcsicmp(path, expected.c_str()) == 0;
        if (!matches) { CloseHandle(process); return nullptr; }
        return process;
    }

    Config& config_;
    Logger& logger_;
    std::filesystem::path log_path_;
    DWORD pid_ = 0;
    bool owned_ = false;
};

// ---------------------------------------------------------------------------
// OpenAI-compatible HTTP server
// ---------------------------------------------------------------------------

// Harness CLI bridge. No Harness source/runtime is embedded in this application.
static std::string HarnessPath(const Config& config) {
    std::string path = config.harness_path;
    if (path.empty()) {
        wchar_t found[32768] = {};
        if (SearchPathW(nullptr, L"dsh.cmd", nullptr, 32768, found, nullptr)) path = WideToUtf8(found);
        else if (SearchPathW(nullptr, L"dsh.exe", nullptr, 32768, found, nullptr)) path = WideToUtf8(found);
    }
    if (path.empty()) throw std::runtime_error("Select the installed Harness CLI path in the Harness tab (harness.path).");
    std::filesystem::path p(Utf8ToWide(path));
    if (std::filesystem::is_directory(p)) p /= L"resources/runtime/cli/bin/dsh.cmd";
    if (ToLowerAscii(PathToUtf8(p.filename())) == "deepseek harness.exe")
        p = p.parent_path() / L"resources/runtime/cli/bin/dsh.cmd";
    if (!std::filesystem::is_regular_file(p)) throw std::runtime_error("Harness CLI not found: " + PathToUtf8(p));
    return PathToUtf8(std::filesystem::absolute(p));
}

static std::wstring HarnessCommand(const Config& config, const std::string& args) {
    auto path = HarnessPath(config);
    auto ext = ToLowerAscii(PathToUtf8(std::filesystem::path(Utf8ToWide(path)).extension()));
    std::wstring command = QuoteArg(Utf8ToWide(path));
    if (!args.empty()) command += L" " + Utf8ToWide(args);
    if (ext == ".cmd" || ext == ".bat") command = L"cmd.exe /d /v:off /s /c \"" + command + L"\"";
    return command;
}

static std::string HarnessArg(const std::string& value) {
    // Task text uses stdin. Reject CMD expansion/control characters in generated arguments.
    if (value.find_first_of("\"\r\n%&|<>^!") != std::string::npos)
        throw std::runtime_error("Unsupported shell character in a Harness option; use the native CLI passthrough for advanced commands.");
    return "\"" + value + "\"";
}

static std::filesystem::path TransferPath(const Config& config, const std::string& value) {
    if (value.empty()) throw std::runtime_error("File path is required");
    const auto workspace = config.WorkspacePath();
    auto p = std::filesystem::path(Utf8ToWide(value));
    if (p.is_relative()) p = workspace / p;
    p = std::filesystem::weakly_canonical(p);
    if (!config.allow_outside_workspace) {
        auto root = ToLowerAscii(PathToUtf8(workspace));
        auto candidate = ToLowerAscii(PathToUtf8(p));
        if (candidate != root && !(StartsWith(candidate, root + "\\") || StartsWith(candidate, root + "/")))
            throw std::runtime_error("File is outside workspace: " + value);
    }
    return p;
}

static std::string UrlEncode(const std::string& value) {
    const char* hex = "0123456789ABCDEF"; std::string out;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c=='-' || c=='_' || c=='.' || c=='~') out += c;
        else { out += '%'; out += hex[c>>4]; out += hex[c&15]; }
    }
    return out;
}
static std::string QueryValue(const std::string& url, const std::string& key) {
    const auto q = url.find('?'); if (q == std::string::npos) return "";
    for (const auto& field : Split(url.substr(q+1), '&')) {
        auto eq = field.find('='); if (field.substr(0,eq) != key || eq == std::string::npos) continue;
        std::string out;
        for (size_t i=eq+1;i<field.size();++i) {
            if (field[i]=='%' && i+2<field.size()) {
                const auto pair = field.substr(i+1,2);
                if (!std::isxdigit(static_cast<unsigned char>(pair[0])) || !std::isxdigit(static_cast<unsigned char>(pair[1]))) throw std::runtime_error("Invalid URL escape");
                out += static_cast<char>(std::stoi(pair,nullptr,16)); i+=2;
            } else out += field[i]=='+' ? ' ' : field[i];
        }
        if (out.find('\0') != std::string::npos) throw std::runtime_error("Invalid file name");
        return out;
    }
    return "";
}
static Json FileDescriptor(const Config& config, const std::filesystem::path& path) {
    Json item = Json::Object();
    item["name"] = PathToUtf8(path.filename()); item["path"] = PathToUtf8(path);
    item["size"] = static_cast<int64_t>(std::filesystem::file_size(path));
    item["download_url"] = "/api/files?path=" + UrlEncode(PathToUtf8(path));
    return item;
}

static AgentResult RunHarness(const Config& config, const AgentRequest& request,
        const std::function<void(const AgentEvent&)>& emit) {
    AgentResult result;
    // Serialize runs in this application: one local model, stable session/file ownership.
    static std::mutex runMutex;
    std::lock_guard<std::mutex> runLock(runMutex);
    std::filesystem::path patchPath;
    try {
        if (g_harnessCancellation.load()) throw std::runtime_error("Harness task cancelled");
        if (config.kobold_auto_start) {
            Logger logger(ExeDir()/"agent.log"); KoboldManager kobold(const_cast<Config&>(config),logger);
            std::string error;
            if (!kobold.Start(error,&g_harnessCancellation)) throw std::runtime_error("Kobold: " + error);
            kobold.Detach();
        }
        const auto cwd = config.WorkspacePath();
        auto outputDir = cwd / L".local-agent" / L"outputs" / Utf8ToWide(RandomId("task-"));
        std::filesystem::create_directories(outputDir);
        std::string args = "--profile " + HarnessArg(request.profile.empty() ? config.harness_profile : request.profile);
        if (!config.harness_args.empty()) args += " " + config.harness_args;
        std::string effort = request.effort.empty() ? config.harness_effort : request.effort;
        if (!effort.empty() && effort != "inherit") {
            // A Cordis override replaces the complete config. Preserve the installed profile's
            // entire model-selection row instead of losing its provider/model when adding effort.
            auto dump = RunProcess(HarnessCommand(config, args + " --dump-config"), cwd, 30000);
            if (dump.exit_code != 0) throw std::runtime_error("Cannot read Harness model selection: " + dump.error);
            auto start = dump.output.find("- id: agent-default-model");
            if (start == std::string::npos) throw std::runtime_error("Harness profile has no agent-default-model; cannot apply effort override");
            auto lineStart = dump.output.rfind('\n',start);
            lineStart = lineStart == std::string::npos ? 0 : lineStart+1;
            const auto indent = start-lineStart;
            std::istringstream lines(dump.output.substr(lineStart)); std::string line, row;
            bool first=true, hasConfig=false;
            while (std::getline(lines,line)) {
                if (!line.empty() && line.back()=='\r') line.pop_back();
                auto pos=line.find_first_not_of(' ');
                if (!first && pos!=std::string::npos && pos<=indent && StartsWith(line.substr(pos),"- ")) break;
                first=false;
                if (pos==std::string::npos || StartsWith(Trim(line),"#")) continue;
                if (StartsWith(Trim(line),"reasoningEffort:")) continue;
                if (Trim(line)=="config:") hasConfig=true;
                row += line.substr(std::min(indent,line.size()))+"\n";
            }
            if (!hasConfig) throw std::runtime_error("Cannot preserve Harness model config for effort override");
            row += "    reasoningEffort: " + Json(effort).Dump(-1) + "\n";
            patchPath = outputDir / L".effort.yml";
            if (!WriteFileUtf8(patchPath,row)) throw std::runtime_error("Cannot write per-task effort patch");
            args += " --patch " + HarnessArg(PathToUtf8(patchPath));
        }
        if (!request.session.empty()) args += " --session-id " + HarnessArg(request.session);
        args += " --json";
        if (!request.harnessArgs.empty()) args += " " + request.harnessArgs;
        args += " -";
        std::string prompt = config.harness_prompt_prefix;
        if (!config.kobold_prefix.empty()) prompt += "\n"+config.kobold_prefix;
        const auto system = config.kobold_override.empty() ? config.system_override : config.kobold_override;
        if (!system.empty()) prompt += "\n" + system;
        if (!config.system_append.empty()) prompt += "\n"+config.system_append;
        if (!request.clientSystem.empty()) prompt += "\nCaller instructions:\n"+request.clientSystem;
        if (request.userContent.IsArray()) {
            for (const auto& block:request.userContent.items) {
                const auto type=block["type"].AsString();
                if (type!="text" && type!="input_text" && type!="output_text")
                    throw std::runtime_error("Upload image/file bytes with /api/files and pass the returned path in files; headless tasks accept file paths.");
            }
        }
        prompt += "\nTask:\n" + ContentText(request.userContent);
        for (const auto& entry : request.files.items) {
            auto path = TransferPath(config,entry.IsString() ? entry.string : entry["path"].AsString());
            if (!std::filesystem::is_regular_file(path)) throw std::runtime_error("Input file missing: " + PathToUtf8(path));
            prompt += "\nInput file (open it with your available file/image tools): " + PathToUtf8(path);
        }
        prompt += "\nWrite deliverable files to: " + PathToUtf8(outputDir) + "\nReport the exact paths of files you create or modify.";
        if (!config.kobold_suffix.empty()) prompt += "\n"+config.kobold_suffix;
        if (!config.harness_prompt_suffix.empty()) prompt += "\n"+config.harness_prompt_suffix;
        result.rawRequest = args+"\n"+prompt;
        bool finalSeen=false;
        std::map<std::string,size_t> calls;
        auto consume = [&](const std::string& line) {
            Json event; std::string error;
            if (!Json::Parse(line,event,error) || !event.IsObject()) return;
            auto type=event["type"].AsString();
            if (type=="session") result.session=event["sessionId"].AsString();
            else if (type=="thinking") { result.thinking += event["text"].AsString(); if (emit) emit({AgentEvent::Type::Thinking,event["text"].AsString()}); }
            else if (type=="tool_call") {
                auto id=event["callId"].AsString(); calls[id]=result.tools.size();
                result.tools.push_back({id,event["tool"].AsString(),event["input"].Dump(-1),"",true});
                if (emit) emit({AgentEvent::Type::ToolStart,"",event["tool"].AsString(),event["input"].Dump(-1)});
            } else if (type=="tool_result") {
                auto it=calls.find(event["callId"].AsString());
                if (it!=calls.end()) {
                    auto& tool=result.tools[it->second]; tool.result=event["result"].AsString(event["result"].Dump(-1)); tool.ok=event["status"].AsString()=="completed";
                    if (emit) emit({AgentEvent::Type::ToolResult,"",tool.name,tool.arguments,tool.result,0,tool.ok});
                }
            } else if (type=="status" && event["phase"].AsString()=="step_end") {
                ++result.steps; MergeUsage(result.usage,event["usage"]);
            } else if (type=="error") result.error=event["message"].AsString(line);
            else if (type=="final") {
                finalSeen=true; result.final=event["text"].AsString(); result.session=event["sessionId"].AsString(result.session);
                if (event["reason"]["kind"].AsString()!="completed") result.error="Harness task did not complete: "+event["reason"].Dump(-1);
            }
        };
        std::string pending;
        auto process = RunProcess(HarnessCommand(config,args),cwd,config.request_timeout_ms,Utf8ToWide(prompt),
            [&](const std::string& chunk) {
                pending += chunk;
                size_t newline;
                while ((newline=pending.find('\n'))!=std::string::npos) {
                    consume(pending.substr(0,newline)); pending.erase(0,newline+1);
                }
            });
        if (!pending.empty()) consume(pending);
        result.rawResponse = process.output + "\n[stderr]\n" + process.error;
        if (process.timed_out) result.error=(g_stopRequested.load() || g_harnessCancellation.load())?"Harness task cancelled":"Harness task timed out";
        else if (process.exit_code!=0) result.error="Harness exited " + std::to_string(process.exit_code)+": "+LimitText(process.error,4000);
        else if (!finalSeen) result.error="Harness returned no final JSON event; check profile and CLI version. "+LimitText(process.error,2000);
        if (!patchPath.empty()) { std::filesystem::remove(patchPath); patchPath.clear(); }
        std::set<std::string> paths;
        auto addFile=[&](const std::filesystem::path& p) { if (std::filesystem::is_regular_file(p) && paths.insert(PathToUtf8(p)).second) result.files.Push(FileDescriptor(config,p)); };
        for (const auto& entry:std::filesystem::recursive_directory_iterator(outputDir)) if (entry.is_regular_file()) addFile(TransferPath(config,PathToUtf8(entry.path())));
        for (const auto& path:request.outputFiles.items) addFile(TransferPath(config,path.AsString()));
    } catch(const std::exception& e) { result.error=e.what(); }
    if (!patchPath.empty()) { std::error_code ec; std::filesystem::remove(patchPath,ec); }
    if (!result.error.empty() && result.final.empty()) result.final="ERROR: "+result.error;
    if (emit) emit({AgentEvent::Type::Done,result.final,"","","",result.steps,result.error.empty()});
    return result;
}

struct HttpRequestData {
    std::string method;
    std::string target;
    std::map<std::string, std::string> headers;
    std::string body;
};

static const char* HttpStatusText(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 422: return "Unprocessable Entity";
        case 500: return "Internal Server Error";
        case 502: return "Bad Gateway";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

static bool RecvMore(SOCKET socket, std::string& buffer) {
    char chunk[16384];
    int received = recv(socket, chunk, sizeof(chunk), 0);
    if (received <= 0) return false;
    buffer.append(chunk, static_cast<size_t>(received));
    return true;
}

static void SendHttpResponse(SOCKET socket, int status, const std::string& contentType,
                             const std::string& body, const std::string& extraHeaders = "") {
    std::string headers = "HTTP/1.1 " + std::to_string(status) + " " + HttpStatusText(status) + "\r\n";
    headers += "Content-Type: " + contentType + "\r\n";
    headers += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    headers += "Connection: close\r\n";
    headers += "Access-Control-Allow-Origin: *\r\n";
    headers += "Access-Control-Allow-Headers: authorization, content-type, x-api-key, x-agent-detail, x-agent-session, x-agent-fields\r\n";
    headers += "Access-Control-Allow-Methods: GET, POST, PUT, DELETE, OPTIONS\r\n";
    headers += extraHeaders;
    headers += "\r\n";
    SendAll(socket, headers.data(), headers.size());
    if (!body.empty()) SendAll(socket, body.data(), body.size());
}

static void SendJson(SOCKET socket, int status, const Json& value) {
    SendHttpResponse(socket, status, "application/json; charset=utf-8", value.Dump(-1));
}

static void SendError(SOCKET socket, int status, const std::string& message) {
    Json error = Json::Object();
    Json detail = Json::Object();
    detail["message"] = message;
    detail["type"] = status >= 500 ? "server_error" : "invalid_request_error";
    error["error"] = detail;
    SendJson(socket, status, error);
}

class SseSocket {
public:
    explicit SseSocket(SOCKET socket) : socket_(socket) {}

    bool Start() {
        std::string headers =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: text/event-stream; charset=utf-8\r\n"
            "Cache-Control: no-cache, no-transform\r\n"
            "Connection: close\r\n"
            "X-Accel-Buffering: no\r\n"
            "Access-Control-Allow-Origin: *\r\n"
            "Access-Control-Allow-Headers: authorization, content-type, x-api-key, x-agent-detail, x-agent-session, x-agent-fields\r\n"
            "\r\n";
        ok_ = SendAll(socket_, headers.data(), headers.size());
        return ok_;
    }

    bool Data(const Json& value) { return Data(value.Dump(-1)); }

    bool Data(const std::string& value) {
        if (!ok_) return false;
        std::string line = "data: " + value + "\n\n";
        ok_ = SendAll(socket_, line.data(), line.size());
        return ok_;
    }

    bool Comment(const std::string& value) {
        if (!ok_) return false;
        std::string line = ": " + ReplaceAll(value, "\n", " ") + "\n\n";
        ok_ = SendAll(socket_, line.data(), line.size());
        return ok_;
    }

    bool Done() {
        if (!ok_) return false;
        const char* done = "data: [DONE]\n\n";
        ok_ = SendAll(socket_, done, std::strlen(done));
        return ok_;
    }

    bool ok() const { return ok_; }

private:
    SOCKET socket_;
    bool ok_ = false;
};

static bool ParseRequestHeaders(const std::string& headerText, HttpRequestData& request) {
    std::istringstream stream(headerText);
    std::string line;
    if (!std::getline(stream, line)) return false;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::istringstream first(line);
    std::string version;
    if (!(first >> request.method >> request.target >> version)) return false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = ToLowerAscii(Trim(line.substr(0, colon)));
        std::string value = Trim(line.substr(colon + 1));
        request.headers[name] = value;
    }
    return true;
}

static bool ReadExact(SOCKET socket, std::string& buffer, size_t size, std::string& output) {
    while (buffer.size() < size) {
        if (!RecvMore(socket, buffer)) return false;
    }
    output = buffer.substr(0, size);
    buffer.erase(0, size);
    return true;
}

static bool ReadLine(SOCKET socket, std::string& buffer, std::string& line) {
    while (true) {
        size_t position = buffer.find("\r\n");
        if (position != std::string::npos) {
            line = buffer.substr(0, position);
            buffer.erase(0, position + 2);
            return true;
        }
        if (buffer.size() > 1024 * 1024) return false;
        if (!RecvMore(socket, buffer)) return false;
    }
}

static bool ReadHttpRequest(SOCKET socket, HttpRequestData& request, std::string& error) {
    std::string buffer;
    size_t headerEnd = std::string::npos;
    while (headerEnd == std::string::npos) {
        if (!RecvMore(socket, buffer)) {
            error = "connection closed before headers";
            return false;
        }
        headerEnd = buffer.find("\r\n\r\n");
        if (buffer.size() > 1024 * 1024) {
            error = "request headers too large";
            return false;
        }
    }
    std::string headerText = buffer.substr(0, headerEnd);
    buffer.erase(0, headerEnd + 4);
    if (!ParseRequestHeaders(headerText, request)) {
        error = "malformed HTTP request line";
        return false;
    }

    auto expect = request.headers.find("expect");
    if (expect != request.headers.end() && ToLowerAscii(expect->second).find("100-continue") != std::string::npos) {
        const char* cont = "HTTP/1.1 100 Continue\r\n\r\n";
        SendAll(socket, cont, std::strlen(cont));
    }

    auto transfer = request.headers.find("transfer-encoding");
    if (transfer != request.headers.end() &&
        ToLowerAscii(transfer->second).find("chunked") != std::string::npos) {
        std::string body;
        while (true) {
            std::string line;
            if (!ReadLine(socket, buffer, line)) {
                error = "malformed chunked request";
                return false;
            }
            size_t semicolon = line.find(';');
            if (semicolon != std::string::npos) line = line.substr(0, semicolon);
            size_t size = 0;
            try { size = static_cast<size_t>(std::stoull(Trim(line), nullptr, 16)); }
            catch (...) { error = "invalid chunk size"; return false; }
            if (size == 0) {
                std::string trailer;
                while (ReadLine(socket, buffer, trailer) && !trailer.empty()) {}
                break;
            }
            std::string chunk;
            if (!ReadExact(socket, buffer, size, chunk)) {
                error = "truncated chunk";
                return false;
            }
            body += chunk;
            std::string crlf;
            if (!ReadExact(socket, buffer, 2, crlf)) {
                error = "missing chunk terminator";
                return false;
            }
            if (body.size() > 64 * 1024 * 1024) {
                error = "request body too large";
                return false;
            }
        }
        request.body = std::move(body);
        return true;
    }

    size_t contentLength = 0;
    auto length = request.headers.find("content-length");
    if (length != request.headers.end()) {
        try { contentLength = static_cast<size_t>(std::stoull(length->second)); }
        catch (...) { error = "invalid Content-Length"; return false; }
    }
    if (contentLength > 64 * 1024 * 1024) {
        error = "request body too large";
        return false;
    }
    if (contentLength > 0) {
        if (!ReadExact(socket, buffer, contentLength, request.body)) {
            error = "truncated request body";
            return false;
        }
    }
    return true;
}

static bool IsLoopbackHost(const std::string& host) {
    const std::string lower = ToLowerAscii(host);
    return lower == "127.0.0.1" || lower == "localhost" || lower == "::1" ||
           StartsWith(lower, "127.");
}

static bool IsWildcardHost(const std::string& host) {
    return host.empty() || host == "0.0.0.0" || host == "::" || host == "*";
}

static bool AuthorizeRequest(const HttpRequestData& request, const Config& config) {
    if (config.api_key.empty()) return true;
    auto authorization = request.headers.find("authorization");
    std::string token;
    if (authorization != request.headers.end()) {
        const std::string value = authorization->second;
        if (ToLowerAscii(value).rfind("bearer ", 0) == 0) token = Trim(value.substr(7));
        else token = Trim(value);
    }
    if (token.empty()) {
        auto apiKey = request.headers.find("x-api-key");
        if (apiKey != request.headers.end()) token = Trim(apiKey->second);
    }
    return token == config.api_key;
}

static std::string HeaderValue(const HttpRequestData& request, const std::string& name) {
    auto it = request.headers.find(ToLowerAscii(name));
    return it == request.headers.end() ? "" : it->second;
}

static bool ExtractChatInput(const Json& body, std::string& system, Json& user, std::string& error) {
    const Json* messages = body.Find("messages");
    if (!messages || !messages->IsArray()) {
        const Json* input = body.Find("input");
        if (input && input->IsString()) {
            user = input->string;
            return true;
        }
        const Json* prompt = body.Find("prompt");
        if (prompt && prompt->IsString()) {
            user = prompt->string;
            return true;
        }
        error = "messages must be a non-empty array";
        return false;
    }
    bool hasUser = false;
    for (const auto& message : messages->items) {
        if (!message.IsObject()) continue;
        const std::string role = message["role"].AsString();
        const Json* content = message.Find("content");
        if (role == "system" || role == "developer") {
            system += ContentText(content ? *content : Json(""));
            if (!system.empty() && system.back() != '\n') system += "\n";
        } else if (role == "user") {
            if (content) {
                user = *content;
                hasUser = true;
            }
        } else if (!hasUser && (role == "tool" || role == "assistant")) {
            if (content) {
                user = ContentText(*content);
                hasUser = true;
            }
        }
    }
    if (!hasUser) {
        error = "no user message found";
        return false;
    }
    if (user.IsString() && user.string.empty()) {
        error = "user message is empty";
        return false;
    }
    return true;
}

class AgentServer {
public:
    AgentServer(Config& config, Agent& agent, PortMapper& mapper, KoboldManager& kobold, Logger& logger)
        : config_(config), agent_(agent), mapper_(mapper), kobold_(kobold), logger_(logger) {}

    ~AgentServer() { Stop(); }

    bool Start(std::string& error) {
        if (running_.load()) return true;
        if (IsWildcardHost(config_.server_host) && config_.api_key.empty() &&
            !config_.allow_no_auth_on_lan) {
            error = "refusing to bind " + config_.server_host +
                    " without server.api_key; set a key or allow_no_auth_on_lan";
            return false;
        }
        if (!IsLoopbackHost(config_.server_host) && config_.api_key.empty() &&
            !config_.allow_no_auth_on_lan) {
            error = "LAN bind requires server.api_key";
            return false;
        }

        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_flags = AI_PASSIVE;
        addrinfo* addresses = nullptr;
        std::string host = config_.server_host;
        if (host.empty()) host = "127.0.0.1";
        if (getaddrinfo(host.c_str(), std::to_string(config_.server_port).c_str(), &hints, &addresses) != 0) {
            error = "cannot resolve listen address";
            return false;
        }
        SOCKET listener = INVALID_SOCKET;
        for (addrinfo* address = addresses; address; address = address->ai_next) {
            listener = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (listener == INVALID_SOCKET) continue;
            BOOL reuse = TRUE;
            setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&reuse), sizeof(reuse));
            if (bind(listener, address->ai_addr, static_cast<int>(address->ai_addrlen)) == 0 &&
                listen(listener, SOMAXCONN) == 0) {
                break;
            }
            closesocket(listener);
            listener = INVALID_SOCKET;
        }
        freeaddrinfo(addresses);
        if (listener == INVALID_SOCKET) {
            error = "cannot bind " + host + ":" + std::to_string(config_.server_port);
            return false;
        }
        sockaddr_in bound{};
        int boundLength = sizeof(bound);
        if (getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &boundLength) == 0) {
            port_ = ntohs(bound.sin_port);
        } else {
            port_ = config_.server_port;
        }
        listener_ = listener;
        g_harnessCancellation.store(0);
        running_ = true;
        acceptThread_ = std::thread([this]() { AcceptLoop(); });
        logger_.Info("OpenAI endpoint listening on " + config_.server_host + ":" +
                     std::to_string(port_));
        return true;
    }

    void Stop() {
        g_harnessCancellation.store(1);
        running_ = false;
        if (listener_ != INVALID_SOCKET) {
            closesocket(listener_);
            listener_ = INVALID_SOCKET;
        }
        if (acceptThread_.joinable()) acceptThread_.join();
        { std::lock_guard<std::mutex> lock(clientMutex_);
          for (auto client:activeClients_) shutdown(client,SD_BOTH); }
        for (auto& worker:workers_) worker.wait();
        workers_.clear();
        port_ = 0;
    }

    bool IsRunning() const { return running_.load(); }
    int Port() const { return port_; }

    Json Status(bool includeKobold = true) {
        Json status = Json::Object();
        status["running"] = running_.load();
        status["host"] = config_.server_host;
        status["port"] = port_;
        status["url"] = "http://" + config_.server_host + ":" + std::to_string(port_);
        status["backend"] = config_.backend;
        status["harness_profile"] = config_.harness_profile;
        status["model"] = "local-agent";
        status["upstream"] = config_.upstream_base;
        status["workspace"] = PathToUtf8(config_.WorkspacePath());
        status["detail"] = config_.detail;
        status["skills"] = static_cast<int>(agent_.Skills().All().size());
        status["plugins"] = static_cast<int>(agent_.Plugins().All().size());
        status["tools"] = static_cast<int>(agent_.Registry().Schemas().Size());
        if (includeKobold) status["kobold"] = kobold_.Status();
        status["port_mappings"] = mapper_.Status();
        return status;
    }

private:
    void AcceptLoop() {
        while (running_.load()) {
            sockaddr_storage address{};
            int length = sizeof(address);
            SOCKET client = accept(listener_, reinterpret_cast<sockaddr*>(&address), &length);
            if (client == INVALID_SOCKET) {
                if (!running_.load()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                continue;
            }
            workers_.erase(std::remove_if(workers_.begin(),workers_.end(),[](auto& worker) {
                return worker.wait_for(std::chrono::seconds(0))==std::future_status::ready;
            }),workers_.end());
            { std::lock_guard<std::mutex> lock(clientMutex_); activeClients_.insert(client); }
            workers_.push_back(std::async(std::launch::async,[this,client]() {
                try { HandleClient(client); } catch (...) {}
                std::lock_guard<std::mutex> lock(clientMutex_);
                activeClients_.erase(client); closesocket(client);
            }));
        }
    }

    static std::string NormalizeBase(std::string base) {
        base = Trim(base);
        while (!base.empty() && base.back() == '/') base.pop_back();
        if (!EndsWith(base, "/v1")) base += "/v1";
        return base;
    }

    void HandleClient(SOCKET client) {
        DWORD timeout = 120000;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<char*>(&timeout), sizeof(timeout));
        HttpRequestData request;
        std::string error;
        if (!ReadHttpRequest(client, request, error)) {
            SendError(client, 400, error);
            return;
        }
        Route(client, request);
    }

    void Route(SOCKET client, const HttpRequestData& request) {
        const std::string method = request.method;
        std::string path = request.target;
        size_t query = path.find('?');
        if (query != std::string::npos) path = path.substr(0, query);
        if (method == "OPTIONS") {
            SendHttpResponse(client, 204, "text/plain", "");
            return;
        }
        if (path == "/health" || path == "/v1/health") {
            SendJson(client, 200, Status());
            return;
        }
        if (!AuthorizeRequest(request, config_)) {
            SendError(client, 401, "invalid or missing API key");
            return;
        }
        if (path == "/api/files") {
            try {
                if (method == "PUT" || method == "POST") {
                    auto name = QueryValue(request.target,"name");
                    if (name.empty()) name="file.bin";
                    if (name.find_first_of("/\\:")!=std::string::npos || name=="." || name=="..") throw std::runtime_error("Use a plain file name");
                    auto file = TransferPath(config_,".local-agent/uploads/"+RandomId()+"-"+name);
                    if (!WriteFileUtf8(file,request.body)) throw std::runtime_error("Cannot save uploaded file");
                    SendJson(client,201,FileDescriptor(config_,file));
                } else if (method=="GET") {
                    auto file=TransferPath(config_,QueryValue(request.target,"path"));
                    if (!std::filesystem::is_regular_file(file)) { SendError(client,404,"File not found"); return; }
                    if (std::filesystem::file_size(file)>64*1024*1024) throw std::runtime_error("Transfer limit is 64 MiB per file");
                    std::string data; if (!ReadFileUtf8(file,data)) throw std::runtime_error("Cannot read file");
                    SendHttpResponse(client,200,"application/octet-stream",data);
                } else SendError(client,405,"Use PUT or GET");
            } catch(const std::exception& e) { SendError(client,400,e.what()); }
            return;
        }
        if (path == "/api/instructions" && method=="GET") {
            Json info=Json::Object(); info["instructions"]=config_.caller_instructions;
            info["skill_template"]=config_.codex_skill; SendJson(client,200,info); return;
        }
        if (path == "/v1/models" && method == "GET") {
            HandleModels(client);
            return;
        }
        if (path == "/v1/chat/completions" && method == "POST") {
            HandleChat(client, request);
            return;
        }
        if (path == "/v1/completions" && method == "POST") {
            HandleCompletions(client, request);
            return;
        }
        if (path == "/v1/responses" && method == "POST") {
            HandleResponses(client, request);
            return;
        }
        if (path == "/api/status" && method == "GET") {
            SendJson(client, 200, Status());
            return;
        }
        if (path == "/api/reload" && method == "POST") {
            agent_.Registry();
            SendJson(client, 200, Json::Object());
            return;
        }
        if (path == "/api/skills" && method == "GET") {
            HandleSkills(client);
            return;
        }
        if (path == "/api/plugins" && method == "GET") {
            HandlePlugins(client);
            return;
        }
        SendError(client, 404, "not found");
    }

    void HandleModels(SOCKET client) {
        Json root = Json::Object();
        root["object"] = "list";
        Json data = Json::Array();
        Json model = Json::Object();
        model["id"] = "local-agent";
        model["object"] = "model";
        model["created"] = static_cast<int64_t>(NowMs() / 1000);
        model["owned_by"] = "local";
        Json agent = Json::Object();
        agent["detail"] = config_.detail;
        agent["tools"] = agent_.Registry().Schemas();
        model["agent"] = agent;
        data.Push(model);
        root["data"] = data;
        SendJson(client, 200, root);
    }

    Json UsageFromResult(const AgentResult& result) {
        Json usage = Json::Object();
        if (result.usage.IsObject() && !result.usage.members.empty()) {
            const int64_t prompt = static_cast<int64_t>(result.usage["prompt_tokens"].AsNumber(result.usage["inputTokens"].AsNumber(0)));
            const int64_t completion = static_cast<int64_t>(result.usage["completion_tokens"].AsNumber(result.usage["outputTokens"].AsNumber(0)));
            usage["prompt_tokens"] = prompt;
            usage["completion_tokens"] = completion;
            usage["total_tokens"] = static_cast<int64_t>(result.usage["total_tokens"].AsNumber(result.usage["totalTokens"].AsNumber(prompt + completion)));
        }
        return usage;
    }

    Json BuildAgentDetail(const AgentResult& result, Detail detail) {
        Json agent = Json::Object();
        agent["files"] = result.files;
        agent["session"] = result.session;
        agent["detail"] = DetailName(detail);
        agent["steps"] = result.steps;
        if (static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) {
            agent["thinking"] = result.thinking;
        }
        if (static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
            Json calls = Json::Array();
            Json results = Json::Array();
            for (const auto& tool : result.tools) {
                Json call = Json::Object();
                call["id"] = tool.id;
                call["name"] = tool.name;
                call["arguments"] = tool.arguments;
                calls.Push(call);
                Json toolResult = Json::Object();
                toolResult["id"] = tool.id;
                toolResult["name"] = tool.name;
                toolResult["ok"] = tool.ok;
                toolResult["result"] = static_cast<int>(detail) >= static_cast<int>(Detail::Code)
                    ? tool.result
                    : LimitText(tool.result, 2000);
                results.Push(toolResult);
            }
            agent["tool_calls"] = calls;
            agent["tool_results"] = results;
        }
        if (static_cast<int>(detail) >= static_cast<int>(Detail::All)) {
            agent["raw_request"] = LimitText(result.rawRequest, 20000);
            agent["raw_response"] = LimitText(result.rawResponse, 20000);
        }
        if (!result.error.empty()) agent["error"] = result.error;
        return agent;
    }

    Json BuildChatCompletion(const AgentResult& result, Detail detail, bool includeUsage) {
        Json response = Json::Object();
        response["id"] = "chatcmpl-" + RandomId();
        response["object"] = "chat.completion";
        response["created"] = static_cast<int64_t>(NowMs() / 1000);
        response["model"] = "local-agent";
        Json choices = Json::Array();
        Json choice = Json::Object();
        choice["index"] = 0;
        Json message = Json::Object();
        message["role"] = "assistant";
        message["content"] = result.final;
        if (static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) {
            message["reasoning_content"] = result.thinking;
        }
        choice["message"] = message;
        choice["finish_reason"] = "stop";
        choices.Push(choice);
        response["choices"] = choices;
        Json usage = UsageFromResult(result);
        if (includeUsage || !usage.members.empty()) response["usage"] = usage;
        response["agent"] = BuildAgentDetail(result, detail);
        return response;
    }

    Detail DetailFromRequest(const HttpRequestData& request, const Json& body) {
        std::string detail = HeaderValue(request, "x-agent-detail");
        if (detail.empty()) detail = body["detail"].AsString();
        if (detail.empty()) detail = config_.detail;
        return ParseDetail(detail);
    }

    std::string SessionFromRequest(const HttpRequestData& request, const Json& body) {
        std::string session = HeaderValue(request, "x-agent-session");
        if (session.empty()) session = body["session_id"].AsString();
        if (session.empty()) session = body["conversation_id"].AsString();
        if (session.empty()) session = body["user"].AsString();
        return session;
    }

    void HarnessOptions(AgentRequest& task, const Json& body) {
        task.effort = body["reasoning_effort"].AsString();
        if (task.effort.empty()) task.effort = body["reasoning"]["effort"].AsString();
        task.profile = body["harness"]["profile"].AsString();
        task.harnessArgs = body["harness"]["args"].AsString();
        task.files = body["files"].IsArray() ? body["files"] : Json::Array();
        task.outputFiles = body["output_files"].IsArray() ? body["output_files"] : Json::Array();
    }

    void HandleChat(SOCKET client, const HttpRequestData& request) {
        Json body;
        std::string parseError;
        if (!Json::Parse(request.body, body, parseError) || !body.IsObject()) {
            SendError(client, 400, "invalid JSON: " + parseError);
            return;
        }
        std::string system;
        Json user;
        std::string inputError;
        if (!ExtractChatInput(body, system, user, inputError)) {
            SendError(client, 400, inputError);
            return;
        }
        const Detail detail = DetailFromRequest(request, body);
        const bool stream = body["stream"].AsBool(false);
        const bool includeUsage = body["stream_options"]["include_usage"].AsBool(false);
        AgentRequest agentRequest;
        HarnessOptions(agentRequest, body);
        agentRequest.userContent = user;
        agentRequest.clientSystem = system;
        agentRequest.session = SessionFromRequest(request, body);
        agentRequest.detail = detail;
        agentRequest.stream = config_.stream;

        if (!stream) {
            AgentResult result = agent_.Run(agentRequest, nullptr);
            SendJson(client, 200, BuildChatCompletion(result, detail, includeUsage));
            return;
        }

        SseSocket sse(client);
        if (!sse.Start()) return;
        const std::string id = "chatcmpl-" + RandomId();
        Json role = Json::Object();
        role["id"] = id;
        role["object"] = "chat.completion.chunk";
        role["created"] = static_cast<int64_t>(NowMs() / 1000);
        role["model"] = "local-agent";
        Json roleChoice = Json::Object();
        roleChoice["index"] = 0;
        Json roleDelta = Json::Object();
        roleDelta["role"] = "assistant";
        roleDelta["content"] = "";
        roleChoice["delta"] = roleDelta;
        roleChoice["finish_reason"] = nullptr;
        Json roleChoices = Json::Array();
        roleChoices.Push(roleChoice);
        role["choices"] = roleChoices;
        sse.Data(role);

        AgentResult result = agent_.Run(agentRequest, [&](const AgentEvent& event) {
            if (event.type == AgentEvent::Type::Thinking &&
                static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) {
                Json chunk = Json::Object();
                chunk["id"] = id;
                chunk["object"] = "chat.completion.chunk";
                chunk["created"] = static_cast<int64_t>(NowMs() / 1000);
                chunk["model"] = "local-agent";
                Json choice = Json::Object();
                choice["index"] = 0;
                Json delta = Json::Object();
                delta["reasoning_content"] = event.text;
                choice["delta"] = delta;
                choice["finish_reason"] = nullptr;
                Json choices = Json::Array();
                choices.Push(choice);
                chunk["choices"] = choices;
                sse.Data(chunk);
            } else if (event.type == AgentEvent::Type::ToolStart &&
                       static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
                Json note = Json::Object();
                note["name"] = event.name;
                note["arguments"] = event.arguments;
                sse.Comment("agent-tool-start " + note.Dump(-1));
            } else if (event.type == AgentEvent::Type::ToolResult &&
                       static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
                Json note = Json::Object();
                note["name"] = event.name;
                note["ok"] = event.ok;
                note["result"] = static_cast<int>(detail) >= static_cast<int>(Detail::Code)
                    ? event.result : LimitText(event.result, 1000);
                sse.Comment("agent-tool-result " + note.Dump(-1));
            }
        });

        sse.Comment("agent-session " + result.session);
        sse.Comment("agent-files " + result.files.Dump(-1));
        if (!result.error.empty()) sse.Comment("agent-error " + result.error);
        const std::string finalText = result.final;
        size_t position = 0;
        while (position < finalText.size()) {
            size_t length = std::min<size_t>(64, finalText.size() - position);
            Json chunk = Json::Object();
            chunk["id"] = id;
            chunk["object"] = "chat.completion.chunk";
            chunk["created"] = static_cast<int64_t>(NowMs() / 1000);
            chunk["model"] = "local-agent";
            Json choice = Json::Object();
            choice["index"] = 0;
            Json delta = Json::Object();
            delta["content"] = finalText.substr(position, length);
            choice["delta"] = delta;
            choice["finish_reason"] = nullptr;
            Json choices = Json::Array();
            choices.Push(choice);
            chunk["choices"] = choices;
            sse.Data(chunk);
            position += length;
        }

        Json finish = Json::Object();
        finish["id"] = id;
        finish["object"] = "chat.completion.chunk";
        finish["created"] = static_cast<int64_t>(NowMs() / 1000);
        finish["model"] = "local-agent";
        Json finishChoice = Json::Object();
        finishChoice["index"] = 0;
        finishChoice["delta"] = Json::Object();
        finishChoice["finish_reason"] = "stop";
        Json finishChoices = Json::Array();
        finishChoices.Push(finishChoice);
        finish["choices"] = finishChoices;
        if (includeUsage) {
            Json usage = UsageFromResult(result);
            if (!usage.members.empty()) finish["usage"] = usage;
        }
        sse.Data(finish);
        sse.Done();
    }

    void HandleCompletions(SOCKET client, const HttpRequestData& request) {
        Json body;
        std::string parseError;
        if (!Json::Parse(request.body, body, parseError) || !body.IsObject()) {
            SendError(client, 400, "invalid JSON: " + parseError);
            return;
        }
        std::string prompt = body["prompt"].AsString();
        if (prompt.empty()) {
            SendError(client, 400, "prompt is required");
            return;
        }
        AgentRequest agentRequest;
        HarnessOptions(agentRequest, body);
        agentRequest.userContent = prompt;
        agentRequest.session = SessionFromRequest(request, body);
        agentRequest.detail = DetailFromRequest(request, body);
        AgentResult result = agent_.Run(agentRequest, nullptr);
        Json response = Json::Object();
        response["id"] = "cmpl-" + RandomId();
        response["object"] = "text_completion";
        response["created"] = static_cast<int64_t>(NowMs() / 1000);
        response["model"] = "local-agent";
        Json choices = Json::Array();
        Json choice = Json::Object();
        choice["text"] = result.final;
        choice["index"] = 0;
        choice["logprobs"] = nullptr;
        choice["finish_reason"] = "stop";
        choices.Push(choice);
        response["choices"] = choices;
        response["agent"] = BuildAgentDetail(result, agentRequest.detail);
        SendJson(client, 200, response);
    }

    void HandleResponses(SOCKET client, const HttpRequestData& request) {
        Json body;
        std::string parseError;
        if (!Json::Parse(request.body, body, parseError) || !body.IsObject()) {
            SendError(client, 400, "invalid JSON: " + parseError);
            return;
        }
        std::string system = body["instructions"].AsString();
        Json user;
        const Json* input = body.Find("input");
        if (input && input->IsString()) {
            user = input->string;
        } else if (input && input->IsArray()) {
            for (const auto& item : input->items) {
                if (item.IsString()) user = item.string;
                else if (item.IsObject() && item["role"].AsString() == "user") {
                    user = item["content"].IsString() ? Json(item["content"].string) : item["content"];
                }
            }
        }
        if (user.IsNull() || (user.IsString() && user.string.empty())) {
            SendError(client, 400, "input is required");
            return;
        }
        AgentRequest agentRequest;
        HarnessOptions(agentRequest, body);
        agentRequest.userContent = user;
        agentRequest.clientSystem = system;
        agentRequest.session = SessionFromRequest(request, body);
        agentRequest.detail = DetailFromRequest(request, body);
        AgentResult result = agent_.Run(agentRequest, nullptr);

        Json response = Json::Object();
        response["id"] = "resp_" + RandomId();
        response["object"] = "response";
        response["created_at"] = static_cast<int64_t>(NowMs() / 1000);
        response["status"] = result.error.empty() ? "completed" : "failed";
        response["model"] = "local-agent";
        Json output = Json::Array();
        Json message = Json::Object();
        message["type"] = "message";
        message["id"] = "msg_" + RandomId();
        message["status"] = "completed";
        message["role"] = "assistant";
        Json content = Json::Array();
        Json part = Json::Object();
        part["type"] = "output_text";
        part["text"] = result.final;
        part["annotations"] = Json::Array();
        content.Push(part);
        message["content"] = content;
        output.Push(message);
        response["output"] = output;
        Json usage = UsageFromResult(result);
        if (!usage.members.empty()) {
            Json mapped = Json::Object();
            mapped["input_tokens"] = usage["prompt_tokens"];
            mapped["output_tokens"] = usage["completion_tokens"];
            mapped["total_tokens"] = usage["total_tokens"];
            response["usage"] = mapped;
        }
        response["agent"] = BuildAgentDetail(result, agentRequest.detail);
        SendJson(client, 200, response);
    }

    void HandleSkills(SOCKET client) {
        Json root = Json::Object();
        Json skills = Json::Array();
        for (const auto& skill : agent_.Skills().All()) {
            Json item = Json::Object();
            item["name"] = skill.name;
            item["description"] = skill.description;
            item["path"] = PathToUtf8(skill.path);
            skills.Push(item);
        }
        root["skills"] = skills;
        SendJson(client, 200, root);
    }

    void HandlePlugins(SOCKET client) {
        Json root = Json::Object();
        Json plugins = Json::Array();
        for (const auto& plugin : agent_.Plugins().All()) {
            Json item = Json::Object();
            item["name"] = plugin.name;
            item["description"] = plugin.description;
            item["manifest"] = PathToUtf8(plugin.manifest);
            plugins.Push(item);
        }
        root["plugins"] = plugins;
        SendJson(client, 200, root);
    }

    Config& config_;
    Agent& agent_;
    PortMapper& mapper_;
    KoboldManager& kobold_;
    Logger& logger_;
    SOCKET listener_ = INVALID_SOCKET;
    std::thread acceptThread_;
    std::vector<std::future<void>> workers_;
    std::mutex clientMutex_;
    std::set<SOCKET> activeClients_;
    std::atomic<bool> running_{false};
    int port_ = 0;
};

// ---------------------------------------------------------------------------
// CLI helpers and commands
// ---------------------------------------------------------------------------

struct CliOptions {
    std::vector<std::string> positionals;
    std::map<std::string, std::string> flags;
    std::set<std::string> switches;
    std::vector<std::string> trailing;

    bool Has(const std::string& name) const {
        return switches.count(name) || flags.count(name);
    }

    std::string Get(const std::string& name, const std::string& fallback = "") const {
        auto it = flags.find(name);
        return it == flags.end() ? fallback : it->second;
    }
};

static CliOptions ParseCli(int argc, wchar_t** argv, int start = 1) {
    static const std::set<std::string> booleanFlags = {
        "json", "stream", "install", "print", "agent", "help", "version", "force",
        "no-stream", "no-auth", "all", "verbose", "detach", "headed", "list",
    };
    CliOptions options;
    for (int i = start; i < argc; ++i) {
        std::string token = WideToUtf8(argv[i]);
        if (token == "--") {
            for (int j = i + 1; j < argc; ++j) options.trailing.push_back(WideToUtf8(argv[j]));
            break;
        }
        if (StartsWith(token, "--")) {
            std::string name = token.substr(2);
            size_t equals = name.find('=');
            if (equals != std::string::npos) {
                options.flags[name.substr(0, equals)] = name.substr(equals + 1);
                continue;
            }
            if (booleanFlags.count(name)) {
                options.switches.insert(name);
                continue;
            }
            if (i + 1 < argc) {
                std::string value = WideToUtf8(argv[i + 1]);
                if (!StartsWith(value, "--")) {
                    options.flags[name] = value;
                    ++i;
                    continue;
                }
            }
            options.switches.insert(name);
        } else {
            options.positionals.push_back(token);
        }
    }
    return options;
}

static std::string ReadStdinText() {
    std::ostringstream stream;
    stream << std::cin.rdbuf();
    return stream.str();
}

static std::vector<std::string> LocalIPv4Addresses() {
    std::vector<std::string> addresses;
    char hostname[256] = {};
    if (gethostname(hostname, sizeof(hostname)) != 0) return addresses;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* results = nullptr;
    if (getaddrinfo(hostname, nullptr, &hints, &results) != 0) return addresses;
    for (addrinfo* address = results; address; address = address->ai_next) {
        char text[INET_ADDRSTRLEN] = {};
        auto* ipv4 = reinterpret_cast<sockaddr_in*>(address->ai_addr);
        if (inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text))) {
            std::string value = text;
            if (!StartsWith(value, "127.") && value != "0.0.0.0") {
                if (std::find(addresses.begin(), addresses.end(), value) == addresses.end()) {
                    addresses.push_back(value);
                }
            }
        }
    }
    freeaddrinfo(results);
    return addresses;
}

static std::string AdvertisedHost(const Config& config) {
    if (!IsWildcardHost(config.server_host)) return config.server_host;
    auto addresses = LocalIPv4Addresses();
    if (!addresses.empty()) return addresses.front();
    return "127.0.0.1";
}

static std::string AgentUrl(const Config& config) {
    std::string host = AdvertisedHost(config);
    if (host.find(':') != std::string::npos && host.front() != '[') host = "[" + host + "]";
    return "http://" + host + ":" + std::to_string(config.server_port);
}

static int RunInteractiveCommand(const std::wstring& commandLine) {
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back(L'\0');
    if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                        &startup, &process)) {
        return -1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}

static std::string JsonString(const Json& value) { return value.Dump(-1); }

static Json ResultToJson(const AgentResult& result, Detail detail, bool includeRaw) {
    Json root = Json::Object();
    root["final"] = result.final;
    root["session"] = result.session;
    root["steps"] = result.steps;
    if (static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) root["thinking"] = result.thinking;
    if (static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
        Json tools = Json::Array();
        for (const auto& tool : result.tools) {
            Json item = Json::Object();
            item["id"] = tool.id;
            item["name"] = tool.name;
            item["arguments"] = tool.arguments;
            item["ok"] = tool.ok;
            item["result"] = static_cast<int>(detail) >= static_cast<int>(Detail::Code)
                ? tool.result : LimitText(tool.result, 2000);
            tools.Push(item);
        }
        root["tools"] = tools;
    }
    if (result.usage.IsObject() && !result.usage.members.empty()) root["usage"] = result.usage;
    if (!result.error.empty()) root["error"] = result.error;
    if (includeRaw || static_cast<int>(detail) >= static_cast<int>(Detail::All)) {
        root["raw_request"] = LimitText(result.rawRequest, 20000);
        root["raw_response"] = LimitText(result.rawResponse, 20000);
    }
    root["files"] = result.files;
    return root;
}

static void PrintResult(const AgentResult& result, Detail detail, bool jsonMode) {
    if (jsonMode || detail == Detail::Json) {
        std::cout << ResultToJson(result, detail, true).Dump(2) << "\n";
        return;
    }
    if (!result.files.items.empty()) std::cerr << "[files] " << result.files.Dump(-1) << "\n";
    if (detail == Detail::Final) {
        std::cout << result.final;
        if (result.final.empty() || result.final.back() != '\n') std::cout << "\n";
        return;
    }
    if (!result.thinking.empty() && static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) {
        std::cout << "[thinking]\n" << result.thinking;
        if (result.thinking.back() != '\n') std::cout << "\n";
        std::cout << "\n";
    }
    if (static_cast<int>(detail) >= static_cast<int>(Detail::Tools) && !result.tools.empty()) {
        std::cout << "[tools]\n";
        for (const auto& tool : result.tools) {
            std::cout << "- " << tool.name << " " << tool.arguments << "\n";
            if (static_cast<int>(detail) >= static_cast<int>(Detail::Code)) {
                std::cout << tool.result << "\n";
            } else {
                std::cout << "  => " << LimitText(tool.result, 500) << "\n";
            }
        }
        std::cout << "\n";
    }
    std::cout << "[final]\n" << result.final;
    if (result.final.empty() || result.final.back() != '\n') std::cout << "\n";
    if (static_cast<int>(detail) >= static_cast<int>(Detail::All)) {
        std::cout << "\n[raw request]\n" << result.rawRequest;
        std::cout << "\n[raw response]\n" << result.rawResponse << "\n";
    }
}

static std::filesystem::path DefaultConfigPath() {
    return ExeDir() / "agent.config.json";
}

static std::filesystem::path ResolveConfigPath(const CliOptions& options) {
    std::string value = options.Get("config");
    if (!value.empty()) return std::filesystem::path(Utf8ToWide(value));
    return DefaultConfigPath();
}

static void EnsureSampleFiles(Config& config) {
    std::error_code ec;
    std::filesystem::create_directories(config.SkillsPath(), ec);
    std::filesystem::create_directories(config.PluginsPath(), ec);
    std::filesystem::create_directories(config.SessionsPath(), ec);

    if (std::filesystem::is_empty(config.SkillsPath(), ec)) {
        std::string skill = R"(---
name: inspect-first
description: Inspect the workspace before editing; prefer small, verified changes.
---

# Inspect first

1. Use `list_dir`, `glob`, or `grep` to find the relevant file.
2. Use `read_file` to inspect exact content.
3. Use `edit_file` for a targeted change; use `write_file` only for a new file.
4. Run the smallest relevant build or test with `shell`.
5. Report exact paths and commands. Do not claim success without checking.
)";
        WriteFileUtf8(config.SkillsPath() / "inspect-first.md", skill);
    }
    if (std::filesystem::is_empty(config.PluginsPath(), ec)) {
        std::string plugin = R"({
  "name": "git_status",
  "description": "Show concise git status for the workspace.",
  "command": "git",
  "args": ["status", "--short"],
  "timeout_ms": 30000,
  "parameters": {
    "type": "object",
    "properties": {},
    "additionalProperties": false
  }
}
)";
        WriteFileUtf8(config.PluginsPath() / "git_status.json", plugin);
    }
}

static int CommandAsk(Config& config, const CliOptions& options, Logger& logger) {
    if (options.Has("workspace")) config.workspace = options.Get("workspace");
    SkillStore skills(config.SkillsPath());
    PluginStore plugins(config.PluginsPath());
    SessionStore sessions(config.SessionsPath());
    skills.Reload();
    plugins.Reload();
    Agent agent(config, skills, plugins, sessions, logger);

    std::string prompt;
    for (size_t i = 1; i < options.positionals.size(); ++i) {
        if (!prompt.empty()) prompt += " ";
        prompt += options.positionals[i];
    }
    if (prompt.empty()) prompt = ReadStdinText();
    if (prompt.empty()) {
        std::cerr << "usage: dsh-agent ask [--detail final|thinking|tools|code|all|json] \"task\"\n";
        return 2;
    }
    Detail detail = ParseDetail(options.Get("detail", config.detail));
    bool jsonMode = options.Has("json") || detail == Detail::Json;
    bool live = options.Has("stream") && !jsonMode;

    AgentRequest request;
    request.userContent = prompt;
    request.clientSystem = options.Get("system");
    request.session = options.Get("session");
    request.effort = options.Get("effort"); request.profile = options.Get("profile");
    request.harnessArgs = options.Get("harness-args");
    std::string jsonError;
    if (options.Has("files-json") && (!Json::Parse(options.Get("files-json"), request.files, jsonError) || !request.files.IsArray())) {
        std::cerr << "files-json must be an array of workspace paths\n"; return 2;
    }
    if (options.Has("outputs-json") && (!Json::Parse(options.Get("outputs-json"), request.outputFiles, jsonError) || !request.outputFiles.IsArray())) {
        std::cerr << "outputs-json must be an array of workspace paths\n"; return 2;
    }
    request.detail = detail;
    request.stream = config.stream;

    bool thinkingHeader = false;
    AgentResult result = agent.Run(request, [&](const AgentEvent& event) {
        if (!live) return;
        if (event.type == AgentEvent::Type::Thinking &&
            static_cast<int>(detail) >= static_cast<int>(Detail::Thinking)) {
            if (!thinkingHeader) {
                std::cerr << "\n[thinking]\n";
                thinkingHeader = true;
            }
            std::cerr << event.text;
        } else if (event.type == AgentEvent::Type::ToolStart &&
                   static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
            std::cerr << "\n[tool] " << event.name << " " << event.arguments << "\n";
        } else if (event.type == AgentEvent::Type::ToolResult &&
                   static_cast<int>(detail) >= static_cast<int>(Detail::Tools)) {
            std::cerr << "[result] "
                      << (static_cast<int>(detail) >= static_cast<int>(Detail::Code)
                              ? event.result : LimitText(event.result, 800))
                      << "\n";
        }
    });
    PrintResult(result, detail, jsonMode);
    return result.error.empty() ? 0 : 1;
}

static int CommandModels(Config& config, const CliOptions& options, Logger& logger) {
    (void)logger;
    std::string base = config.upstream_base;
    while (!base.empty() && base.back() == '/') base.pop_back();
    if (!EndsWith(base, "/v1")) base += "/v1";
    HttpResponse response = HttpRequest("GET", base + "/models", {}, "", 15000);
    if (!response.error.empty()) {
        std::cerr << "models: " << response.error << "\n";
        return 1;
    }
    Json root;
    std::string error;
    if (!Json::Parse(response.raw, root, error)) {
        std::cerr << "models: invalid JSON: " << error << "\n";
        return 1;
    }
    if (options.Has("json")) {
        std::cout << root.Dump(2) << "\n";
        return 0;
    }
    const Json* data = root.Find("data");
    if (data && data->IsArray()) {
        for (const auto& item : data->items) std::cout << item["id"].AsString() << "\n";
    }
    return 0;
}

static int CommandStatus(Config& config, const CliOptions& options, Logger& logger, KoboldManager& kobold) {
    Json status = Json::Object();
    status["exe"] = PathToUtf8(ExePath());
    status["config"] = PathToUtf8(config.config_path);
    status["workspace"] = PathToUtf8(config.WorkspacePath());
    status["server"] = config.server_host + ":" + std::to_string(config.server_port);
    status["url"] = AgentUrl(config) + "/v1";
    status["model"] = config.model;
    status["detail"] = config.detail;
    status["upstream"] = config.upstream_base;
    status["kobold"] = kobold.Status();
    SkillStore skillStore(config.SkillsPath());
    PluginStore pluginStore(config.PluginsPath());
    skillStore.Reload();
    pluginStore.Reload();
    status["skills"] = static_cast<int>(skillStore.All().size());
    status["plugins"] = static_cast<int>(pluginStore.All().size());
    Json lan = Json::Array();
    for (const auto& address : LocalIPv4Addresses()) {
        lan.Push("http://" + address + ":" + std::to_string(config.server_port));
    }
    status["lan"] = lan;
    if (options.Has("json")) {
        std::cout << status.Dump(2) << "\n";
        return 0;
    }
    std::cout << "config     " << PathToUtf8(config.config_path) << "\n";
    std::cout << "workspace  " << PathToUtf8(config.WorkspacePath()) << "\n";
    std::cout << "server     " << config.server_host << ":" << config.server_port << "\n";
    std::cout << "model      " << config.model << "\n";
    std::cout << "detail     " << config.detail << "\n";
    std::cout << "upstream   " << config.upstream_base << "\n";
    std::cout << "kobold     " << (kobold.IsRunning() ? (kobold.IsOwned() ? "running (owned)" : "running (external)") : "stopped") << "\n";
    std::cout << "skills     " << skillStore.All().size() << "\n";
    std::cout << "plugins    " << pluginStore.All().size() << "\n";
    for (const auto& address : LocalIPv4Addresses()) {
        std::cout << "lan        http://" << address << ":" << config.server_port << "/v1\n";
    }
    (void)logger;
    return 0;
}

static std::string ConfigValue(const Config& config, const std::string& key) {
    if (key == "backend") return config.backend;
    if (key == "harness.path") return config.harness_path;
    if (key == "harness.args") return config.harness_args;
    if (key == "harness.profile") return config.harness_profile;
    if (key == "harness.reasoning_effort") return config.harness_effort;
    if (key == "harness.prompt_prefix") return config.harness_prompt_prefix;
    if (key == "harness.prompt_suffix") return config.harness_prompt_suffix;
    if (key == "caller_instructions") return config.caller_instructions;
    if (key == "server.host") return config.server_host;
    if (key == "server.port") return std::to_string(config.server_port);
    if (key == "server.api_key") return config.api_key;
    if (key == "workspace") return config.workspace;
    if (key == "detail") return config.detail;
    if (key == "auto_start_server") return config.auto_start_server ? "true" : "false";
    if (key == "upstream.base_url") return config.upstream_base;
    if (key == "upstream.api_key") return config.upstream_key;
    if (key == "upstream.model") return config.model;
    if (key == "upstream.temperature") return std::to_string(config.temperature);
    if (key == "upstream.max_tokens") return std::to_string(config.max_tokens);
    if (key == "upstream.max_steps") return std::to_string(config.max_steps);
    if (key == "upstream.stream") return config.stream ? "true" : "false";
    if (key == "prompts.system_override") return config.system_override;
    if (key == "prompts.system_append") return config.system_append;
    if (key == "prompts.kobold_prefix") return config.kobold_prefix;
    if (key == "prompts.kobold_suffix") return config.kobold_suffix;
    if (key == "prompts.kobold_override") return config.kobold_override;
    if (key == "prompts.codex_skill") return config.codex_skill;
    if (key == "kobold.exe") return config.kobold_exe;
    if (key == "kobold.config") return config.kobold_config;
    if (key == "kobold.model") return config.kobold_model;
    if (key == "kobold.args") return config.kobold_args;
    if (key == "kobold.port") return std::to_string(config.kobold_port);
    if (key == "kobold.auto_start") return config.kobold_auto_start ? "true" : "false";
    if (key == "skills_dir") return config.skills_dir;
    if (key == "plugins_dir") return config.plugins_dir;
    if (key == "sessions_dir") return config.sessions_dir;
    return "";
}

static bool SetConfigValue(Config& config, const std::string& key, const std::string& value,
                           std::string& error) {
    auto asBool = [&]() { return ToLowerAscii(value) == "true" || value == "1" || value == "yes"; };
    auto asInt = [&](int fallback) {
        try { return std::stoi(value); } catch (...) { return fallback; }
    };
    if (key == "backend") { config.backend = value; return true; }
    if (key == "harness.path") { config.harness_path = value; return true; }
    if (key == "harness.args") { config.harness_args = value; return true; }
    if (key == "harness.profile") { config.harness_profile = value; return true; }
    if (key == "harness.reasoning_effort") { config.harness_effort = value; return true; }
    if (key == "harness.prompt_prefix") { config.harness_prompt_prefix = value; return true; }
    if (key == "harness.prompt_suffix") { config.harness_prompt_suffix = value; return true; }
    if (key == "caller_instructions") { config.caller_instructions = value; return true; }
    if (key == "server.host") config.server_host = value;
    else if (key == "server.port") config.server_port = asInt(config.server_port);
    else if (key == "server.api_key") config.api_key = value;
    else if (key == "workspace") config.workspace = value;
    else if (key == "detail") config.detail = DetailName(ParseDetail(value));
    else if (key == "auto_start_server") config.auto_start_server = asBool();
    else if (key == "upstream.base_url") config.upstream_base = value;
    else if (key == "upstream.api_key") config.upstream_key = value;
    else if (key == "upstream.model") config.model = value;
    else if (key == "upstream.temperature") { try { config.temperature = std::stod(value); } catch (...) {} }
    else if (key == "upstream.max_tokens") config.max_tokens = asInt(config.max_tokens);
    else if (key == "upstream.max_steps") config.max_steps = asInt(config.max_steps);
    else if (key == "upstream.stream") config.stream = asBool();
    else if (key == "prompts.system_override") config.system_override = value;
    else if (key == "prompts.system_append") config.system_append = value;
    else if (key == "prompts.kobold_prefix") config.kobold_prefix = value;
    else if (key == "prompts.kobold_suffix") config.kobold_suffix = value;
    else if (key == "prompts.kobold_override") config.kobold_override = value;
    else if (key == "prompts.codex_skill") config.codex_skill = value;
    else if (key == "kobold.exe") config.kobold_exe = value;
    else if (key == "kobold.config") config.kobold_config = value;
    else if (key == "kobold.model") config.kobold_model = value;
    else if (key == "kobold.args") config.kobold_args = value;
    else if (key == "kobold.port") config.kobold_port = asInt(config.kobold_port);
    else if (key == "kobold.auto_start") config.kobold_auto_start = asBool();
    else if (key == "skills_dir") config.skills_dir = value;
    else if (key == "plugins_dir") config.plugins_dir = value;
    else if (key == "sessions_dir") config.sessions_dir = value;
    else {
        error = "unknown config key: " + key;
        return false;
    }
    return true;
}

static int CommandConfig(Config& config, const CliOptions& options, Logger& logger) {
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "show";
    if (sub == "path") {
        std::cout << PathToUtf8(config.config_path) << "\n";
        return 0;
    }
    if (sub == "show" || sub == "json") {
        std::cout << config.ToJson().Dump(2) << "\n";
        return 0;
    }
    if (sub == "get") {
        const std::string key = options.positionals.size() > 2 ? options.positionals[2] : "";
        std::cout << ConfigValue(config, key) << "\n";
        return key.empty() ? 2 : 0;
    }
    if (sub == "set") {
        if (options.positionals.size() < 4) {
            std::cerr << "usage: config set <key> <value>\n";
            return 2;
        }
        std::string error;
        if (!SetConfigValue(config, options.positionals[2], options.positionals[3], error)) {
            std::cerr << error << "\n";
            return 1;
        }
        if (!config.Save()) {
            std::cerr << "could not save config\n";
            return 1;
        }
        logger.Info("config " + options.positionals[2] + " updated");
        return 0;
    }
    if (sub == "edit") {
        RunInteractiveCommand(L"notepad.exe " + QuoteArg(config.config_path.wstring()));
        return 0;
    }
    std::cerr << "usage: config path|show|get <key>|set <key> <value>|edit\n";
    return 2;
}

static int CommandKobold(Config& config, const CliOptions& options, Logger& logger) {
    KoboldManager manager(config, logger);
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "status";
    if (sub == "status") {
        Json status = manager.Status();
        if (options.Has("json")) std::cout << status.Dump(2) << "\n";
        else {
            std::cout << "running  " << (status["running"].AsBool() ? "yes" : "no") << "\n";
            std::cout << "owned    " << (status["owned"].AsBool() ? "yes" : "no") << "\n";
            std::cout << "base     " << status["base_url"].AsString() << "\n";
            std::cout << "exe      " << config.kobold_exe << "\n";
            std::cout << "config   " << config.kobold_config << "\n";
        }
        return 0;
    }
    if (sub == "start") {
        std::string error;
        if (!manager.Start(error)) {
            std::cerr << "kobold start failed: " << error << "\n";
            return 1;
        }
        manager.Detach();
        std::cout << "KoboldCpp is listening at " << manager.BaseUrl() << "\n";
        return 0;
    }
    if (sub == "stop") {
        manager.Stop();
        std::cout << "KoboldCpp stop requested\n";
        return 0;
    }
    if (sub == "restart") {
        manager.Stop();
        std::string error;
        if (!manager.Start(error)) {
            std::cerr << "kobold restart failed: " << error << "\n";
            return 1;
        }
        manager.Detach();
        std::cout << "KoboldCpp restarted at " << manager.BaseUrl() << "\n";
        return 0;
    }
    if (sub == "log") {
        std::cout << manager.LogTail(120);
        return 0;
    }
    std::cerr << "usage: kobold status|start|stop|restart|log\n";
    return 2;
}

static int CommandSkills(Config& config, const CliOptions& options) {
    SkillStore store(config.SkillsPath());
    store.Reload();
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "list";
    if (sub == "list") {
        for (const auto& skill : store.All()) {
            std::cout << skill.name << "\t" << skill.description << "\n";
        }
        return 0;
    }
    if (sub == "dir") {
        std::cout << PathToUtf8(store.Dir()) << "\n";
        return 0;
    }
    if (sub == "show") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        const Skill* skill = store.Find(name);
        if (!skill) {
            std::cerr << "skill not found: " << name << "\n";
            return 1;
        }
        std::cout << skill->body;
        return 0;
    }
    if (sub == "save") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        if (name.empty()) {
            std::cerr << "usage: skills save <name> [--description text]\n";
            return 2;
        }
        std::string body = ReadStdinText();
        if (body.empty()) {
            std::cerr << "skill body must be provided on stdin\n";
            return 2;
        }
        std::string error;
        if (!store.Save(name, options.Get("description", "Local skill"), body, error)) {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "saved skill " << name << "\n";
        return 0;
    }
    if (sub == "delete" || sub == "remove") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        std::string error;
        if (!store.Remove(name, error)) {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "deleted skill " << name << "\n";
        return 0;
    }
    if (sub == "edit") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        const Skill* skill = store.Find(name);
        if (!skill) {
            std::cerr << "skill not found: " << name << "\n";
            return 1;
        }
        RunInteractiveCommand(L"notepad.exe " + QuoteArg(skill->path.wstring()));
        return 0;
    }
    std::cerr << "usage: skills list|show <name>|save <name>|delete <name>|edit <name>|dir\n";
    return 2;
}

static int CommandPlugins(Config& config, const CliOptions& options) {
    PluginStore store(config.PluginsPath());
    store.Reload();
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "list";
    if (sub == "list") {
        for (const auto& plugin : store.All()) {
            std::cout << plugin.name << "\t" << plugin.description << "\n";
        }
        return 0;
    }
    if (sub == "dir") {
        std::cout << PathToUtf8(store.Dir()) << "\n";
        return 0;
    }
    if (sub == "add") {
        const std::string path = options.positionals.size() > 2 ? options.positionals[2] : "";
        if (path.empty()) {
            std::cerr << "usage: plugins add <manifest.json>\n";
            return 2;
        }
        std::string error;
        if (!store.Add(std::filesystem::path(Utf8ToWide(path)), error)) {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "plugin added\n";
        return 0;
    }
    if (sub == "remove" || sub == "delete") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        std::string error;
        if (!store.Remove(name, error)) {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "plugin removed\n";
        return 0;
    }
    if (sub == "reload") {
        store.Reload();
        std::cout << "plugins reloaded\n";
        return 0;
    }
    std::cerr << "usage: plugins list|add <manifest>|remove <name>|reload|dir\n";
    return 2;
}

static bool ParseHostPort(const std::string& value, std::string& host, int& port) {
    size_t colon = value.rfind(':');
    if (colon == std::string::npos) return false;
    host = value.substr(0, colon);
    if (host.empty()) host = "127.0.0.1";
    try { port = std::stoi(value.substr(colon + 1)); } catch (...) { return false; }
    return port > 0 && port < 65536;
}

static int CommandPortmap(Config& config, const CliOptions& options, Logger& logger) {
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "list";
    if (sub == "list") {
        for (const auto& mapping : config.port_mappings) {
            std::cout << mapping.name << "\t" << mapping.listen_host << ":" << mapping.listen_port
                      << " -> " << mapping.target_host << ":" << mapping.target_port
                      << (mapping.enabled ? "  enabled" : "  disabled") << "\n";
        }
        return 0;
    }
    if (sub == "add") {
        if (options.positionals.size() < 5) {
            std::cerr << "usage: portmap add <name> <listen host:port> <target host:port>\n";
            return 2;
        }
        PortMapping mapping;
        mapping.name = options.positionals[2];
        if (!ParseHostPort(options.positionals[3], mapping.listen_host, mapping.listen_port) ||
            !ParseHostPort(options.positionals[4], mapping.target_host, mapping.target_port)) {
            std::cerr << "invalid host:port\n";
            return 2;
        }
        config.port_mappings.push_back(mapping);
        config.Save();
        std::cout << "mapping added\n";
        return 0;
    }
    if (sub == "remove" || sub == "delete") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        auto it = std::remove_if(config.port_mappings.begin(), config.port_mappings.end(),
                                 [&](const PortMapping& mapping) { return mapping.name == name; });
        if (it == config.port_mappings.end()) {
            std::cerr << "mapping not found: " << name << "\n";
            return 1;
        }
        config.port_mappings.erase(it, config.port_mappings.end());
        config.Save();
        std::cout << "mapping removed\n";
        return 0;
    }
    if (sub == "start") {
        PortMapper mapper(config);
        std::string error;
        if (!mapper.StartAll(error)) {
            std::cerr << error << "\n";
            return 1;
        }
        std::cout << "port mappings started; press Ctrl+C to stop\n";
        while (!g_stopRequested.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        mapper.StopAll();
        return 0;
    }
    if (sub == "stop") {
        std::cout << "port mappings run in the process that started them; use Ctrl+C there\n";
        return 0;
    }
    std::cerr << "usage: portmap list|add|remove|start|stop\n";
    (void)logger;
    return 2;
}

static int CommandPrompt(Config& config, const CliOptions& options) {
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "list";
    const std::vector<std::string> names = {
        "system_override", "system_append", "kobold_prefix", "kobold_suffix",
        "kobold_override", "codex_skill", "caller_instructions", "harness.prompt_prefix", "harness.prompt_suffix",
    };
    if (sub == "list") {
        for (const auto& name : names) {
            std::cout << name << "\t" << ConfigValue(config, (name=="caller_instructions" || StartsWith(name,"harness.")) ? name : "prompts." + name).size() << " bytes\n";
        }
        return 0;
    }
    if (sub == "get") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        std::cout << ConfigValue(config, (name=="caller_instructions" || StartsWith(name,"harness.")) ? name : "prompts." + name);
        return 0;
    }
    if (sub == "set") {
        const std::string name = options.positionals.size() > 2 ? options.positionals[2] : "";
        std::string value = options.Get("value");
        if (value.empty()) value = ReadStdinText();
        std::string error;
        if (!SetConfigValue(config, (name=="caller_instructions" || StartsWith(name,"harness.")) ? name : "prompts." + name, value, error)) {
            std::cerr << error << "\n";
            return 1;
        }
        config.Save();
        std::cout << "prompt " << name << " saved\n";
        return 0;
    }
    std::cerr << "usage: prompt list|get <name>|set <name>\n";
    return 2;
}

static int CommandFields(Config& config, const CliOptions& options) {
    const std::string sub = options.positionals.size() > 1 ? options.positionals[1] : "get";
    if (sub == "get") {
        std::cout << config.fields.Dump(2) << "\n";
        return 0;
    }
    if (sub == "set") {
        std::string value = options.Get("value");
        if (value.empty() && options.positionals.size() > 2) value = options.positionals[2];
        if (value.empty()) value = ReadStdinText();
        Json root;
        std::string error;
        if (!Json::Parse(value, root, error) || !root.IsObject()) {
            std::cerr << "fields must be a JSON object: " << error << "\n";
            return 2;
        }
        config.fields = root;
        config.Save();
        std::cout << "fields saved\n";
        return 0;
    }
    if (sub == "models") {
        std::cout << config.model_fields.Dump(2) << "\n";
        return 0;
    }
    std::cerr << "usage: fields get|set '<json>'\n";
    return 2;
}

static std::string UserHome() {
    wchar_t buffer[MAX_PATH * 2] = {};
    DWORD length = GetEnvironmentVariableW(L"USERPROFILE", buffer, static_cast<DWORD>(std::size(buffer)));
    if (length > 0) return WideToUtf8(std::wstring(buffer, length));
    return PathToUtf8(std::filesystem::current_path());
}

static std::string BuildCodexSkill(const Config& config) {
    std::string text = config.codex_skill.empty() ? Config::DefaultCodexSkill() : config.codex_skill;
    std::string url = AgentUrl(config);
    std::string lan;
    for (const auto& address : LocalIPv4Addresses()) {
        lan += "http://" + address + ":" + std::to_string(config.server_port) + "/v1\n";
    }
    text = ReplaceAll(text, "{{url}}", url);
    text = ReplaceAll(text, "{{cli}}", PathToUtf8(ExePath()));
    text = ReplaceAll(text, "{{model}}", "local-agent");
    text = ReplaceAll(text, "{{detail}}", config.detail);
    text = ReplaceAll(text, "{{lan_urls}}", lan);
    text += "\n" + config.caller_instructions + "\n";
    return text;
}

static int CommandCodexSkill(Config& config, const CliOptions& options) {
    std::string text = BuildCodexSkill(config);
    bool install = options.Has("install");
    bool print = options.Has("print") || !install;
    if (print) std::cout << text;
    if (install) {
        std::string directory = options.Get("dir");
        if (directory.empty()) directory = UserHome() + "\\.codex\\skills\\local-agent";
        std::filesystem::path dir(Utf8ToWide(directory));
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (!WriteFileUtf8(dir / "SKILL.md", text)) {
            std::cerr << "could not write " << PathToUtf8(dir / "SKILL.md")
                      << "; printing the skill instead\n";
            std::cout << text;
            return 0;
        }
        std::cout << "installed Codex skill at " << PathToUtf8(dir / "SKILL.md") << "\n";
    }
    return 0;
}

static std::string CodexToml(const Config& config) {
    std::string url = AgentUrl(config) + "/v1";
    std::ostringstream stream;
    stream << "# ~/.codex/config.toml — generated by local-agent\n";
    stream << "model = \"local-agent\"\n";
    stream << "model_provider = \"local-agent\"\n\n";
    stream << "[model_providers.local-agent]\n";
    stream << "name = \"Local Agent\"\n";
    stream << "base_url = \"" << url << "\"\n";
    stream << "wire_api = \"chat\"\n";
    stream << "env_key = \"LOCAL_AGENT_KEY\"\n";
    stream << "requires_openai_auth = false\n";
    return stream.str();
}

static int CommandCodexConfig(Config& config, const CliOptions& options) {
    if (options.Has("json")) {
        Json root = Json::Object();
        root["url"] = AgentUrl(config) + "/v1";
        root["model"] = "local-agent";
        root["toml"] = CodexToml(config);
        std::cout << root.Dump(2) << "\n";
        return 0;
    }
    std::cout << CodexToml(config);
    return 0;
}

static int CommandCodex(Config& config, const CliOptions& options) {
    std::string command = "codex";
    command += " -c model_provider=local-agent";
    command += " -c \"model_providers.local-agent.name=Local Agent\"";
    command += " -c \"model_providers.local-agent.base_url=" + AgentUrl(config) + "/v1\"";
    command += " -c \"model_providers.local-agent.wire_api=chat\"";
    command += " -c \"model_providers.local-agent.env_key=LOCAL_AGENT_KEY\"";
    command += " -c \"model_providers.local-agent.requires_openai_auth=false\"";
    command += " -m local-agent";
    for (const auto& arg : options.trailing) command += " " + arg;
    if (options.Has("print")) {
        std::cout << command << "\n";
        return 0;
    }
    SetEnvironmentVariableW(L"LOCAL_AGENT_KEY", Utf8ToWide(config.api_key).c_str());
    SetEnvironmentVariableW(L"LOCAL_AGENT_URL", Utf8ToWide(AgentUrl(config) + "/v1").c_str());
    int code = RunInteractiveCommand(L"cmd.exe /d /s /c \"" + Utf8ToWide(command) + L"\"");
    if (code < 0) {
        std::cerr << "could not launch Codex; print the provider block with `codex-config`\n";
        return 1;
    }
    return code;
}

static int CommandServe(Config& config, const CliOptions& options, Logger& logger) {
    if (options.Has("host")) config.server_host = options.Get("host");
    if (options.Has("port")) config.server_port = std::stoi(options.Get("port", std::to_string(config.server_port)));
    if (options.Has("api-key")) config.api_key = options.Get("api-key");
    if (options.Has("workspace")) config.workspace = options.Get("workspace");
    if (options.Has("model")) config.model = options.Get("model");
    if (options.Has("upstream")) config.upstream_base = options.Get("upstream");
    if (options.Has("detail")) config.detail = DetailName(ParseDetail(options.Get("detail")));

    SkillStore skills(config.SkillsPath());
    PluginStore plugins(config.PluginsPath());
    SessionStore sessions(config.SessionsPath());
    skills.Reload();
    plugins.Reload();
    Agent agent(config, skills, plugins, sessions, logger);
    KoboldManager kobold(config, logger);
    PortMapper mapper(config);
    AgentServer server(config, agent, mapper, kobold, logger);

    if (config.kobold_auto_start) kobold.AutoStart();
    if (config.port_mappings_auto_start) {
        std::string mappingError;
        if (!mapper.StartAll(mappingError)) logger.Warn("port mappings: " + mappingError);
    }
    std::string error;
    if (!server.Start(error)) {
        std::cerr << "server start failed: " << error << "\n";
        return 1;
    }
    std::cout << "local-agent listening at " << AgentUrl(config) << "/v1\n";
    for (const auto& address : LocalIPv4Addresses()) {
        std::cout << "LAN: http://" << address << ":" << config.server_port << "/v1\n";
    }
    std::cout << "model: local-agent, upstream: " << config.upstream_base << "\n";
    std::cout << "Press Ctrl+C to stop.\n";
    while (!g_stopRequested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    server.Stop();
    mapper.StopAll();
    if (config.stop_kobold_on_exit && kobold.IsOwned()) kobold.Stop();
    return 0;
}

static void PrintUsage() {
    std::cout <<
        "local-agent — a single-file subordinate agent for Codex and LAN clients\n\n"
        "Usage:\n"
        "  dsh-agent gui\n"
        "  dsh-agent harness -- <all original dsh arguments>\n"
        "  dsh-agent files put <local-path> <name> | get <remote-path> <local-path> [--url URL]\n"
        "  dsh-agent instructions\n"
        "  ask options: --effort inherit|LEVEL --profile NAME --harness-args ARGS --files-json ARRAY --outputs-json ARRAY\n"
        "  dsh-agent serve [--host HOST] [--port PORT] [--api-key KEY]\n"
        "  dsh-agent ask [--detail final|thinking|tools|code|all|json] [--session ID] [task]\n"
        "  dsh-agent status [--json]\n"
        "  dsh-agent models [--json]\n"
        "  dsh-agent config path|show|get <key>|set <key> <value>|edit\n"
        "  dsh-agent kobold status|start|stop|restart|log\n"
        "  dsh-agent skills list|show <name>|save <name>|delete <name>|edit <name>|dir\n"
        "  dsh-agent plugins list|add <manifest>|remove <name>|reload|dir\n"
        "  dsh-agent portmap list|add <name> <listen host:port> <target host:port>|remove <name>|start\n"
        "  dsh-agent prompt list|get <name>|set <name>\n"
        "  dsh-agent fields get|set '<json>'\n"
        "  dsh-agent codex-skill [--install] [--dir PATH] [--print]\n"
        "  dsh-agent codex-config [--json]\n"
        "  dsh-agent codex [--print] [-- codex args]\n"
        "  dsh-agent lan\n"
        "  dsh-agent version\n\n"
        "Detail levels:\n"
        "  final     final text only\n"
        "  thinking  final + model reasoning\n"
        "  tools     final + reasoning + tool calls/results\n"
        "  code      tools plus full tool output/code\n"
        "  all       everything plus raw upstream request/response\n"
        "  json      structured JSON record\n\n"
        "Examples:\n"
        "  dsh-agent ask --detail final \"list the files in the workspace\"\n"
        "  dsh-agent ask --detail thinking --session job1 \"read package.json\"\n"
        "  dsh-agent serve --host 0.0.0.0 --port 1145 --api-key secret\n"
        "  dsh-agent codex-skill --install\n";
}

static int RunGui(Config& config, Logger& logger);

static int CommandHarness(Config& config, const CliOptions& options) {
    std::string args;
    for (const auto& arg:options.trailing) {
        if (!args.empty()) args += " ";
        args += HarnessArg(arg);
    }
    if (args.empty()) args="--help";
    try { return RunInteractiveCommand(HarnessCommand(config,args)); }
    catch(const std::exception& e) { std::cerr << e.what() << "\n"; return 1; }
}

static int CommandFiles(Config& config, const CliOptions& options) {
    if (options.positionals.size()<4) { std::cerr << "files put <local-path> <name> | files get <remote-path> <local-path> [--url URL]\n"; return 2; }
    const auto sub=options.positionals[1];
    std::string url=options.Get("url",AgentUrl(config));
    while (!url.empty() && url.back()=='/') url.pop_back();
    std::vector<std::pair<std::string,std::string>> headers;
    if (!config.api_key.empty()) headers.emplace_back("Authorization","Bearer "+config.api_key);
    std::string data;
    if (sub=="put") {
        auto source=std::filesystem::path(Utf8ToWide(options.positionals[2]));
        if (!std::filesystem::is_regular_file(source) || std::filesystem::file_size(source)>64*1024*1024 || !ReadFileUtf8(source,data)) {
            std::cerr << "Cannot read input or file exceeds 64 MiB\n"; return 1;
        }
        headers.emplace_back("Content-Type","application/octet-stream");
    } else if (sub!="get") return 2;
    auto response=HttpRequest(sub=="put"?"PUT":"GET",url+"/api/files?"+(sub=="put"?"name=":"path=")+UrlEncode(sub=="put"?options.positionals[3]:options.positionals[2]),headers,data,config.request_timeout_ms);
    if (!response.error.empty() || response.status<200 || response.status>=300) { std::cerr << response.error << response.raw << "\n"; return 1; }
    if (sub=="get") {
        if (!WriteFileUtf8(std::filesystem::absolute(std::filesystem::path(Utf8ToWide(options.positionals[3]))),response.raw)) return 1;
    } else std::cout << response.raw << "\n";
    return 0;
}

static int RunCli(int argc, wchar_t** argv) {
    CliOptions options = ParseCli(argc, argv);
    if (options.Has("help") || options.Has("h")) {
        PrintUsage();
        return 0;
    }
    // Double-clicking the executable passes no arguments. That is the GUI path;
    // use `dsh-agent.exe help` or `--help` for the console command list.
    const std::string command = options.positionals.empty() ? "gui" : options.positionals[0];
    if (command == "help") {
        PrintUsage();
        return 0;
    }
    if (command == "version" || options.Has("version")) {
        std::cout << "local-agent 0.2.0 (installed Harness CLI bridge)\n";
        return 0;
    }

    std::filesystem::path configPath = ResolveConfigPath(options);
    Config config = Config::Load(configPath);
    config.config_path = configPath;
    if (!std::filesystem::exists(configPath)) {
        config.Save();
    }
    // User Skills and Plugins are preserved; startup does not generate samples.
    Logger logger(ExeDir() / "agent.log");
    logger.Info("command: " + command);

    if (command == "harness") return CommandHarness(config,options);
    if (command == "files") return CommandFiles(config,options);
    if (command == "instructions") { std::cout << config.caller_instructions << "\n"; return 0; }
    if (command == "gui") {
        return RunGui(config, logger);
    }
    if (command == "serve") {
        return CommandServe(config, options, logger);
    }
    if (command == "ask" || command == "chat" || command == "run") {
        return CommandAsk(config, options, logger);
    }
    if (command == "status") {
        KoboldManager manager(config, logger);
        return CommandStatus(config, options, logger, manager);
    }
    if (command == "models") {
        return CommandModels(config, options, logger);
    }
    if (command == "config") {
        return CommandConfig(config, options, logger);
    }
    if (command == "kobold") {
        return CommandKobold(config, options, logger);
    }
    if (command == "skills") {
        return CommandSkills(config, options);
    }
    if (command == "plugins") {
        return CommandPlugins(config, options);
    }
    if (command == "portmap" || command == "ports") {
        return CommandPortmap(config, options, logger);
    }
    if (command == "prompt" || command == "prompts") {
        return CommandPrompt(config, options);
    }
    if (command == "fields") {
        return CommandFields(config, options);
    }
    if (command == "codex-skill") {
        return CommandCodexSkill(config, options);
    }
    if (command == "codex-config") {
        return CommandCodexConfig(config, options);
    }
    if (command == "codex") {
        return CommandCodex(config, options);
    }
    if (command == "lan") {
        for (const auto& address : LocalIPv4Addresses()) {
            std::cout << "http://" << address << ":" << config.server_port << "/v1\n";
        }
        return 0;
    }
    std::cerr << "unknown command: " << command << "\n\n";
    PrintUsage();
    return 2;
}

// ---------------------------------------------------------------------------
// Win32 configuration GUI
// ---------------------------------------------------------------------------

enum : int {
    ID_TAB = 1000,
    ID_GENERAL_HOST, ID_GENERAL_PORT, ID_GENERAL_KEY, ID_GENERAL_WORKSPACE,
    ID_GENERAL_BROWSE_WORKSPACE, ID_GENERAL_UPSTREAM, ID_GENERAL_MODEL,
    ID_GENERAL_DETAIL, ID_GENERAL_MAX_STEPS, ID_GENERAL_STREAM,
    ID_GENERAL_SAVE, ID_GENERAL_START, ID_GENERAL_STOP, ID_GENERAL_STATUS,
    ID_KOBOLD_EXE, ID_KOBOLD_EXE_BROWSE, ID_KOBOLD_CONFIG, ID_KOBOLD_CONFIG_BROWSE,
    ID_KOBOLD_ARGS, ID_KOBOLD_HOST, ID_KOBOLD_PORT, ID_KOBOLD_AUTO,
    ID_KOBOLD_START, ID_KOBOLD_STOP, ID_KOBOLD_STATUS_TEXT, ID_KOBOLD_LOG,
    ID_MAP_LIST, ID_MAP_NAME, ID_MAP_LISTEN, ID_MAP_TARGET, ID_MAP_ENABLED,
    ID_MAP_ADD, ID_MAP_UPDATE, ID_MAP_REMOVE, ID_MAP_START, ID_MAP_STOP, ID_MAP_STATUS,
    ID_PROMPT_COMBO, ID_PROMPT_EDIT, ID_PROMPT_SAVE, ID_PROMPT_CODEX, ID_PROMPT_NOTE,
    ID_SKILL_LIST, ID_SKILL_NAME, ID_SKILL_DESC, ID_SKILL_BODY,
    ID_SKILL_SAVE, ID_SKILL_DELETE, ID_SKILL_RELOAD, ID_SKILL_FOLDER, ID_SKILL_NOTE,
    ID_PLUGIN_LIST, ID_PLUGIN_INFO, ID_PLUGIN_ADD, ID_PLUGIN_REMOVE,
    ID_PLUGIN_RELOAD, ID_PLUGIN_FOLDER, ID_PLUGIN_NOTE,
    ID_HARNESS_PATH=2000, ID_HARNESS_BROWSE, ID_HARNESS_PROFILE, ID_HARNESS_ARGS,
    ID_HARNESS_EFFORT, ID_HARNESS_SAVE, ID_HARNESS_IMPORT,
};

struct GuiState {
    Config& config;
    Logger& logger;
    SkillStore skills;
    PluginStore plugins;
    SessionStore sessions;
    Agent agent;
    KoboldManager kobold;
    PortMapper mapper;
    AgentServer server;

    GuiState(Config& c, Logger& l)
        : config(c), logger(l), skills(c.SkillsPath()), plugins(c.PluginsPath()),
          sessions(c.SessionsPath()), agent(c, skills, plugins, sessions, logger),
          kobold(c, logger), mapper(c), server(c, agent, mapper, kobold, logger) {
        skills.Reload();
        plugins.Reload();
    }
};

struct Gui {
    GuiState* state = nullptr;
    HWND hwnd = nullptr;
    HWND tabs = nullptr;
    HWND pages[7] = {};
    HWND harnessPath=nullptr, harnessProfile=nullptr, harnessArgs=nullptr, harnessEffort=nullptr;
    HFONT font = nullptr;
    HFONT mono = nullptr;

    HWND host = nullptr;
    HWND port = nullptr;
    HWND apiKey = nullptr;
    HWND workspace = nullptr;
    HWND upstream = nullptr;
    HWND model = nullptr;
    HWND detail = nullptr;
    HWND maxSteps = nullptr;
    HWND stream = nullptr;
    HWND generalStatus = nullptr;

    HWND koboldExe = nullptr;
    HWND koboldConfig = nullptr;
    HWND koboldArgs = nullptr;
    HWND koboldHost = nullptr;
    HWND koboldPort = nullptr;
    HWND koboldAuto = nullptr;
    HWND koboldStatusText = nullptr;
    HWND koboldLog = nullptr;

    HWND mapList = nullptr;
    HWND mapName = nullptr;
    HWND mapListen = nullptr;
    HWND mapTarget = nullptr;
    HWND mapEnabled = nullptr;
    HWND mapStatus = nullptr;

    HWND promptCombo = nullptr;
    HWND promptEdit = nullptr;
    HWND promptNote = nullptr;

    HWND skillList = nullptr;
    HWND skillName = nullptr;
    HWND skillDesc = nullptr;
    HWND skillBody = nullptr;
    HWND skillNote = nullptr;

    HWND pluginList = nullptr;
    HWND pluginInfo = nullptr;
    HWND pluginNote = nullptr;

    std::string promptKey = "system_override";
    int selectedMapping = -1;
    std::future<std::pair<DWORD, std::string>> koboldOperation;
    std::atomic<int> cancelKobold{0};
    std::future<std::pair<bool, std::string>> statusOperation;
    bool koboldRunning = false;
    bool koboldStopPending = false;
    std::string cachedLog;
    std::vector<std::string> lanAddresses;
    int64_t lanUpdated = 0;
};

static std::string WindowText(HWND window) {
    int length = GetWindowTextLengthW(window);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    GetWindowTextW(window, text.data(), length + 1);
    text.resize(static_cast<size_t>(length));
    std::string value = WideToUtf8(text);
    return ReplaceAll(ReplaceAll(value, "\r\n", "\n"), "\r", "\n");
}

static void SetWindowTextUtf8(HWND window, const std::string& text) {
    std::string normalized = ReplaceAll(ReplaceAll(text, "\r\n", "\n"), "\r", "\n");
    normalized = ReplaceAll(normalized, "\n", "\r\n");
    std::wstring wide = Utf8ToWide(normalized);
    if (GetWindowTextLengthW(window) == static_cast<int>(wide.size())) {
        std::wstring previous(wide.size() + 1, 0);
        GetWindowTextW(window, previous.data(), static_cast<int>(previous.size()));
        previous.resize(wide.size());
        if (previous == wide) return;
    }
    SetWindowTextW(window, wide.c_str());
}

static HWND MakeControl(HWND parent, const wchar_t* className, const wchar_t* text,
                        DWORD style, int x, int y, int width, int height, int id,
                        HFONT font) {
    HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style,
                                   x, y, width, height, parent,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandleW(nullptr), nullptr);
    if (control && font) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    return control;
}

static HWND MakeLabel(HWND parent, const std::wstring& text, int x, int y, int w, int h, HFONT font) {
    return MakeControl(parent, L"STATIC", text.c_str(), SS_LEFT, x, y, w, h, 0, font);
}

static HWND MakeEdit(HWND parent, int x, int y, int w, int h, int id, HFONT font,
                     bool multiline = false, bool readOnly = false) {
    DWORD style = WS_TABSTOP | ES_LEFT;
    if (multiline) style |= ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
    if (readOnly) style |= ES_READONLY;
    return MakeControl(parent, L"EDIT", L"", WS_BORDER | style, x, y, w, h, id, font);
}

static HWND MakeButton(HWND parent, const std::wstring& text, int x, int y, int w, int h,
                       int id, HFONT font) {
    return MakeControl(parent, L"BUTTON", text.c_str(), BS_PUSHBUTTON | WS_TABSTOP,
                       x, y, w, h, id, font);
}

static HWND MakeCheck(HWND parent, const std::wstring& text, int x, int y, int w, int h,
                      int id, HFONT font) {
    return MakeControl(parent, L"BUTTON", text.c_str(), BS_AUTOCHECKBOX | WS_TABSTOP,
                       x, y, w, h, id, font);
}

static HWND MakeCombo(HWND parent, int x, int y, int w, int h, int id, HFONT font) {
    return MakeControl(parent, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                       x, y, w, h, id, font);
}

static HWND MakeList(HWND parent, int x, int y, int w, int h, int id, HFONT font) {
    return MakeControl(parent, L"LISTBOX", L"", WS_BORDER | WS_VSCROLL | LBS_NOTIFY | WS_TABSTOP,
                       x, y, w, h, id, font);
}

static void SetCheck(HWND control, bool value) {
    SendMessageW(control, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
}

static bool GetCheck(HWND control) {
    return SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static void ComboAdd(HWND combo, const std::string& value) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Utf8ToWide(value).c_str()));
}

static void ComboSelect(HWND combo, const std::string& value) {
    int index = static_cast<int>(SendMessageW(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                              reinterpret_cast<LPARAM>(Utf8ToWide(value).c_str())));
    SendMessageW(combo, CB_SETCURSEL, index < 0 ? 0 : index, 0);
}

static std::string ComboValue(HWND combo) {
    int index = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (index < 0) return "";
    int length = static_cast<int>(SendMessageW(combo, CB_GETLBTEXTLEN, index, 0));
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
    text.resize(static_cast<size_t>(length));
    return WideToUtf8(text);
}

static std::wstring BrowseForFile(HWND owner, const wchar_t* filter, const wchar_t* title) {
    wchar_t buffer[MAX_PATH * 4] = {};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = buffer;
    dialog.nMaxFile = static_cast<DWORD>(std::size(buffer));
    dialog.lpstrTitle = title;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (GetOpenFileNameW(&dialog)) return buffer;
    return L"";
}

static std::wstring BrowseForFolder(HWND owner, const wchar_t* title) {
    BROWSEINFOW browse{};
    browse.hwndOwner = owner;
    browse.lpszTitle = title;
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST item = SHBrowseForFolderW(&browse);
    if (!item) return L"";
    wchar_t path[MAX_PATH * 4] = {};
    SHGetPathFromIDListW(item, path);
    CoTaskMemFree(item);
    return path;
}

static void ErrorBox(HWND owner, const std::string& message) {
    MessageBoxW(owner, Utf8ToWide(message).c_str(), L"Local Agent", MB_OK | MB_ICONERROR);
}

static void InfoBox(HWND owner, const std::string& message) {
    MessageBoxW(owner, Utf8ToWide(message).c_str(), L"Local Agent", MB_OK | MB_ICONINFORMATION);
}

static void AddTab(HWND tabs, int index, const wchar_t* text) {
    TCITEMW item{};
    item.mask = TCIF_TEXT;
    item.pszText = const_cast<wchar_t*>(text);
    TabCtrl_InsertItem(tabs, index, &item);
}

static void SwitchTab(Gui& gui, int index) {
    for (int i = 0; i < 7; ++i) {
        ShowWindow(gui.pages[i], i == index ? SW_SHOW : SW_HIDE);
    }
}

static void CreateGeneralPage(Gui& gui) {
    HWND page = gui.pages[0];
    int y = 18;
    MakeLabel(page, L"Host", 20, y, 120, 22, gui.font);
    gui.host = MakeEdit(page, 150, y, 220, 24, ID_GENERAL_HOST, gui.font);
    MakeLabel(page, L"Port", 390, y, 50, 22, gui.font);
    gui.port = MakeEdit(page, 440, y, 80, 24, ID_GENERAL_PORT, gui.font);
    y += 38;
    MakeLabel(page, L"API key", 20, y, 120, 22, gui.font);
    gui.apiKey = MakeEdit(page, 150, y, 370, 24, ID_GENERAL_KEY, gui.font);
    y += 38;
    MakeLabel(page, L"Workspace", 20, y, 120, 22, gui.font);
    gui.workspace = MakeEdit(page, 150, y, 520, 24, ID_GENERAL_WORKSPACE, gui.font);
    MakeButton(page, L"Browse", 680, y, 80, 24, ID_GENERAL_BROWSE_WORKSPACE, gui.font);
    y += 38;
    MakeLabel(page, L"Legacy upstream", 20, y, 120, 22, gui.font);
    gui.upstream = MakeEdit(page, 150, y, 520, 24, ID_GENERAL_UPSTREAM, gui.font);
    y += 38;
    MakeLabel(page, L"Legacy model", 20, y, 120, 22, gui.font);
    gui.model = MakeEdit(page, 150, y, 300, 24, ID_GENERAL_MODEL, gui.font);
    y += 38;
    MakeLabel(page, L"Detail", 20, y, 120, 22, gui.font);
    gui.detail = MakeCombo(page, 150, y, 180, 200, ID_GENERAL_DETAIL, gui.font);
    for (const char* value : {"final", "thinking", "tools", "code", "all", "json"}) ComboAdd(gui.detail, value);
    MakeLabel(page, L"Max steps", 360, y, 80, 22, gui.font);
    gui.maxSteps = MakeEdit(page, 450, y, 70, 24, ID_GENERAL_MAX_STEPS, gui.font);
    gui.stream = MakeCheck(page, L"Legacy stream", 540, y, 160, 24, ID_GENERAL_STREAM, gui.font);
    y += 46;
    MakeButton(page, L"Save config", 150, y, 120, 30, ID_GENERAL_SAVE, gui.font);
    MakeButton(page, L"Start server", 280, y, 120, 30, ID_GENERAL_START, gui.font);
    MakeButton(page, L"Stop server", 410, y, 120, 30, ID_GENERAL_STOP, gui.font);
    y += 46;
    gui.generalStatus = MakeEdit(page, 20, y, 840, 170, ID_GENERAL_STATUS, gui.mono, true, true);
}

static void CreateKoboldPage(Gui& gui) {
    HWND page = gui.pages[1];
    int y = 18;
    MakeLabel(page, L"Executable", 20, y, 120, 22, gui.font);
    gui.koboldExe = MakeEdit(page, 150, y, 540, 24, ID_KOBOLD_EXE, gui.font);
    MakeButton(page, L"Browse", 700, y, 80, 24, ID_KOBOLD_EXE_BROWSE, gui.font);
    y += 38;
    MakeLabel(page, L"Config (.kcpps)", 20, y, 120, 22, gui.font);
    gui.koboldConfig = MakeEdit(page, 150, y, 540, 24, ID_KOBOLD_CONFIG, gui.font);
    MakeButton(page, L"Browse", 700, y, 80, 24, ID_KOBOLD_CONFIG_BROWSE, gui.font);
    y += 38;
    MakeLabel(page, L"Extra args", 20, y, 120, 22, gui.font);
    gui.koboldArgs = MakeEdit(page, 150, y, 540, 24, ID_KOBOLD_ARGS, gui.font);
    y += 38;
    MakeLabel(page, L"Host", 20, y, 120, 22, gui.font);
    gui.koboldHost = MakeEdit(page, 150, y, 160, 24, ID_KOBOLD_HOST, gui.font);
    MakeLabel(page, L"Port", 330, y, 50, 22, gui.font);
    gui.koboldPort = MakeEdit(page, 380, y, 80, 24, ID_KOBOLD_PORT, gui.font);
    gui.koboldAuto = MakeCheck(page, L"Auto-start", 490, y, 130, 24, ID_KOBOLD_AUTO, gui.font);
    y += 44;
    MakeButton(page, L"Start Kobold", 150, y, 120, 30, ID_KOBOLD_START, gui.font);
    MakeButton(page, L"Stop Kobold", 280, y, 120, 30, ID_KOBOLD_STOP, gui.font);
    y += 44;
    gui.koboldStatusText = MakeLabel(page, L"", 20, y, 840, 24, gui.font);
    y += 30;
    gui.koboldLog = MakeEdit(page, 20, y, 840, 260, ID_KOBOLD_LOG, gui.mono, true, true);
}

static void CreateNetworkPage(Gui& gui) {
    HWND page = gui.pages[2];
    gui.mapList = MakeList(page, 20, 40, 300, 420, ID_MAP_LIST, gui.font);
    MakeLabel(page, L"Name", 340, 50, 80, 22, gui.font);
    gui.mapName = MakeEdit(page, 430, 48, 400, 24, ID_MAP_NAME, gui.font);
    MakeLabel(page, L"Listen", 340, 88, 80, 22, gui.font);
    gui.mapListen = MakeEdit(page, 430, 86, 400, 24, ID_MAP_LISTEN, gui.font);
    MakeLabel(page, L"Target", 340, 126, 80, 22, gui.font);
    gui.mapTarget = MakeEdit(page, 430, 124, 400, 24, ID_MAP_TARGET, gui.font);
    gui.mapEnabled = MakeCheck(page, L"Enabled", 430, 160, 100, 24, ID_MAP_ENABLED, gui.font);
    MakeButton(page, L"Add", 340, 200, 90, 28, ID_MAP_ADD, gui.font);
    MakeButton(page, L"Update", 440, 200, 90, 28, ID_MAP_UPDATE, gui.font);
    MakeButton(page, L"Remove", 540, 200, 90, 28, ID_MAP_REMOVE, gui.font);
    MakeButton(page, L"Start maps", 340, 240, 120, 28, ID_MAP_START, gui.font);
    MakeButton(page, L"Stop maps", 470, 240, 120, 28, ID_MAP_STOP, gui.font);
    gui.mapStatus = MakeEdit(page, 340, 285, 520, 170, ID_MAP_STATUS, gui.mono, true, true);
}

static void CreatePromptPage(Gui& gui) {
    HWND page = gui.pages[3];
    MakeLabel(page, L"Prompt", 20, 42, 80, 22, gui.font);
    gui.promptCombo = MakeCombo(page, 100, 40, 300, 240, ID_PROMPT_COMBO, gui.font);
    for (const char* value : {"system_override", "system_append", "kobold_prefix", "kobold_suffix",
                              "kobold_override", "codex_skill", "caller_instructions", "harness.prompt_prefix", "harness.prompt_suffix", "fields", "model_fields"}) {
        ComboAdd(gui.promptCombo, value);
    }
    MakeButton(page, L"Save prompt", 420, 40, 120, 26, ID_PROMPT_SAVE, gui.font);
    MakeButton(page, L"Install Codex skill", 550, 40, 160, 26, ID_PROMPT_CODEX, gui.font);
    gui.promptEdit = MakeEdit(page, 20, 80, 840, 410, ID_PROMPT_EDIT, gui.mono, true);
    gui.promptNote = MakeLabel(page, L"", 20, 500, 840, 24, gui.font);
}

static void CreateSkillPage(Gui& gui) {
    HWND page = gui.pages[4];
    gui.skillList = MakeList(page, 20, 40, 240, 420, ID_SKILL_LIST, gui.font);
    MakeLabel(page, L"Name", 280, 50, 80, 22, gui.font);
    gui.skillName = MakeEdit(page, 360, 48, 300, 24, ID_SKILL_NAME, gui.font);
    MakeLabel(page, L"Description", 280, 88, 80, 22, gui.font);
    gui.skillDesc = MakeEdit(page, 360, 86, 500, 24, ID_SKILL_DESC, gui.font);
    MakeLabel(page, L"Body", 280, 126, 80, 22, gui.font);
    gui.skillBody = MakeEdit(page, 280, 150, 580, 300, ID_SKILL_BODY, gui.mono, true);
    MakeButton(page, L"Save", 280, 465, 80, 28, ID_SKILL_SAVE, gui.font);
    MakeButton(page, L"Delete", 370, 465, 80, 28, ID_SKILL_DELETE, gui.font);
    MakeButton(page, L"Reload", 460, 465, 80, 28, ID_SKILL_RELOAD, gui.font);
    MakeButton(page, L"Open folder", 550, 465, 100, 28, ID_SKILL_FOLDER, gui.font);
    gui.skillNote = MakeLabel(page, L"", 280, 500, 580, 24, gui.font);
}

static void CreatePluginPage(Gui& gui) {
    HWND page = gui.pages[5];
    gui.pluginList = MakeList(page, 20, 40, 300, 420, ID_PLUGIN_LIST, gui.font);
    gui.pluginInfo = MakeEdit(page, 340, 40, 520, 330, ID_PLUGIN_INFO, gui.mono, true, true);
    MakeButton(page, L"Add plugin", 340, 385, 110, 28, ID_PLUGIN_ADD, gui.font);
    MakeButton(page, L"Remove", 460, 385, 90, 28, ID_PLUGIN_REMOVE, gui.font);
    MakeButton(page, L"Reload", 560, 385, 80, 28, ID_PLUGIN_RELOAD, gui.font);
    MakeButton(page, L"Open folder", 650, 385, 110, 28, ID_PLUGIN_FOLDER, gui.font);
    gui.pluginNote = MakeLabel(page, L"", 340, 430, 520, 24, gui.font);
}

static void LoadGeneral(Gui& gui) {
    const Config& config = gui.state->config;
    SetWindowTextUtf8(gui.host, config.server_host);
    SetWindowTextUtf8(gui.port, std::to_string(config.server_port));
    SetWindowTextUtf8(gui.apiKey, config.api_key);
    SetWindowTextUtf8(gui.workspace, config.workspace);
    SetWindowTextUtf8(gui.upstream, config.upstream_base);
    SetWindowTextUtf8(gui.model, config.model);
    ComboSelect(gui.detail, config.detail);
    SetWindowTextUtf8(gui.maxSteps, std::to_string(config.max_steps));
    SetCheck(gui.stream, config.stream);
}

static void SaveGeneral(Gui& gui) {
    Config& config = gui.state->config;
    config.server_host = WindowText(gui.host);
    config.server_port = std::max(1, std::atoi(WindowText(gui.port).c_str()));
    config.api_key = WindowText(gui.apiKey);
    config.workspace = WindowText(gui.workspace);
    config.upstream_base = WindowText(gui.upstream);
    config.model = WindowText(gui.model);
    config.detail = ComboValue(gui.detail);
    config.max_steps = std::max(1, std::atoi(WindowText(gui.maxSteps).c_str()));
    config.stream = GetCheck(gui.stream);
    if (config.Save()) {
        gui.state->skills.Reload();
        gui.state->plugins.Reload();
        SetWindowTextUtf8(gui.generalStatus, "Saved " + PathToUtf8(config.config_path));
    } else {
        ErrorBox(gui.hwnd, "Could not save config");
    }
}

static void LoadKoboldFields(Gui& gui) {
    const Config& config = gui.state->config;
    SetWindowTextUtf8(gui.koboldExe, config.kobold_exe);
    SetWindowTextUtf8(gui.koboldConfig, config.kobold_config);
    SetWindowTextUtf8(gui.koboldArgs, config.kobold_args);
    SetWindowTextUtf8(gui.koboldHost, config.kobold_host);
    SetWindowTextUtf8(gui.koboldPort, std::to_string(config.kobold_port));
    SetCheck(gui.koboldAuto, config.kobold_auto_start);
}

static void StartGuiKobold(Gui& gui, bool stop = false);

static void RefreshStatus(Gui& gui) {
    if (!gui.state) return;
    if (gui.koboldOperation.valid() && gui.koboldOperation.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = gui.koboldOperation.get();
        gui.state->kobold.Adopt(result.first);
        if (!result.second.empty() && !gui.cancelKobold.load()) ErrorBox(gui.hwnd, result.second);
        if (gui.koboldStopPending) {
            gui.koboldStopPending = false;
            StartGuiKobold(gui, true);
        }
    }
    if (gui.statusOperation.valid() && gui.statusOperation.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto result = gui.statusOperation.get();
        gui.koboldRunning = result.first;
        gui.cachedLog = std::move(result.second);
    }
    if (!gui.statusOperation.valid()) {
        Config snapshot = gui.state->config;
        Logger* logger = &gui.state->logger;
        gui.statusOperation = std::async(std::launch::async, [snapshot, logger]() mutable {
            KoboldManager manager(snapshot, *logger);
            return std::make_pair(manager.IsRunning(), manager.LogTail(120));
        });
    }
    Json status = gui.state->server.Status(false);
    status["kobold"]["running"] = gui.koboldRunning;
    status["kobold"]["owned"] = gui.state->kobold.IsOwned();
    std::ostringstream text;
    text << "server: " << (status["running"].AsBool() ? "running" : "stopped")
         << "  " << status["url"].AsString() << "\n";
    text << "workspace: " << status["workspace"].AsString() << "\n";
    text << "backend: " << gui.state->config.backend << "  Harness profile: " << gui.state->config.harness_profile
         << "  effort: " << gui.state->config.harness_effort << "\n";
    text << "Harness: " << gui.state->config.harness_path << "\n";
    text << "legacy upstream: " << status["upstream"].AsString() << "\n";
    text << "skills: " << status["skills"].AsNumber() << "  plugins: " << status["plugins"].AsNumber()
         << "  tools: " << status["tools"].AsNumber() << "\n";
    text << "kobold: " << (status["kobold"]["running"].AsBool() ? "running" : "stopped")
         << (status["kobold"]["owned"].AsBool() ? " (owned)" : " (external)") << "\n";
    if (gui.lanUpdated == 0 || NowMs() - gui.lanUpdated > 30000) {
        gui.lanAddresses = LocalIPv4Addresses();
        gui.lanUpdated = NowMs();
    }
    for (const auto& address : gui.lanAddresses) {
        text << "LAN: http://" << address << ":" << gui.state->config.server_port << "/v1\n";
    }
    SetWindowTextUtf8(gui.generalStatus, text.str());
    SetWindowTextUtf8(gui.koboldStatusText,
                      (gui.koboldRunning
                           ? (gui.state->kobold.IsOwned() ? "running (owned)" : "running (external)")
                           : "stopped"));
    const std::string& log = gui.cachedLog;
    SetWindowTextUtf8(gui.koboldLog, log.empty() ? "(no log yet)" : log);
}

static void ReloadMappings(Gui& gui) {
    SendMessageW(gui.mapList, LB_RESETCONTENT, 0, 0);
    for (const auto& mapping : gui.state->config.port_mappings) {
        std::string text = mapping.name + "  " + mapping.listen_host + ":" +
                           std::to_string(mapping.listen_port) + " -> " +
                           mapping.target_host + ":" + std::to_string(mapping.target_port) +
                           (mapping.enabled ? "" : " [off]");
        SendMessageW(gui.mapList, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Utf8ToWide(text).c_str()));
    }
}

static void ShowMapping(Gui& gui, int index) {
    if (index < 0 || index >= static_cast<int>(gui.state->config.port_mappings.size())) return;
    const PortMapping& mapping = gui.state->config.port_mappings[index];
    gui.selectedMapping = index;
    SetWindowTextUtf8(gui.mapName, mapping.name);
    SetWindowTextUtf8(gui.mapListen, mapping.listen_host + ":" + std::to_string(mapping.listen_port));
    SetWindowTextUtf8(gui.mapTarget, mapping.target_host + ":" + std::to_string(mapping.target_port));
    SetCheck(gui.mapEnabled, mapping.enabled);
}

static void SaveMapping(Gui& gui, bool update) {
    std::string listenHost;
    std::string targetHost;
    int listenPort = 0;
    int targetPort = 0;
    if (!ParseHostPort(WindowText(gui.mapListen), listenHost, listenPort) ||
        !ParseHostPort(WindowText(gui.mapTarget), targetHost, targetPort)) {
        ErrorBox(gui.hwnd, "listen and target must be host:port");
        return;
    }
    PortMapping mapping;
    mapping.name = WindowText(gui.mapName);
    if (mapping.name.empty()) mapping.name = "mapping";
    mapping.listen_host = listenHost;
    mapping.listen_port = listenPort;
    mapping.target_host = targetHost;
    mapping.target_port = targetPort;
    mapping.enabled = GetCheck(gui.mapEnabled);
    if (update && gui.selectedMapping >= 0 &&
        gui.selectedMapping < static_cast<int>(gui.state->config.port_mappings.size())) {
        gui.state->config.port_mappings[gui.selectedMapping] = mapping;
    } else {
        gui.state->config.port_mappings.push_back(mapping);
    }
    gui.state->config.Save();
    ReloadMappings(gui);
}

static void ReloadSkillList(Gui& gui) {
    gui.state->skills.Reload();
    SendMessageW(gui.skillList, LB_RESETCONTENT, 0, 0);
    for (const auto& skill : gui.state->skills.All()) {
        SendMessageW(gui.skillList, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Utf8ToWide(skill.name).c_str()));
    }
}

static void ShowSkill(Gui& gui, int index) {
    auto all = gui.state->skills.All();
    if (index < 0 || index >= static_cast<int>(all.size())) return;
    const Skill& skill = all[index];
    SetWindowTextUtf8(gui.skillName, skill.name);
    SetWindowTextUtf8(gui.skillDesc, skill.description);
    SetWindowTextUtf8(gui.skillBody, skill.body);
    SetWindowTextUtf8(gui.skillNote, PathToUtf8(skill.path));
}

static void ReloadPluginList(Gui& gui) {
    gui.state->plugins.Reload();
    SendMessageW(gui.pluginList, LB_RESETCONTENT, 0, 0);
    for (const auto& plugin : gui.state->plugins.All()) {
        SendMessageW(gui.pluginList, LB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(Utf8ToWide(plugin.name).c_str()));
    }
}

static void ShowPlugin(Gui& gui, int index) {
    auto all = gui.state->plugins.All();
    if (index < 0 || index >= static_cast<int>(all.size())) return;
    std::string text;
    ReadFileUtf8(all[index].manifest, text);
    SetWindowTextUtf8(gui.pluginInfo, text);
    SetWindowTextUtf8(gui.pluginNote, PathToUtf8(all[index].manifest));
}

static void LoadPrompt(Gui& gui) {
    gui.promptKey = ComboValue(gui.promptCombo);
    if (gui.promptKey == "fields") {
        SetWindowTextUtf8(gui.promptEdit, gui.state->config.fields.Dump(2));
    } else if (gui.promptKey == "model_fields") {
        SetWindowTextUtf8(gui.promptEdit, gui.state->config.model_fields.Dump(2));
    } else {
        SetWindowTextUtf8(gui.promptEdit, ConfigValue(gui.state->config, (gui.promptKey=="caller_instructions" || StartsWith(gui.promptKey,"harness.")) ? gui.promptKey : "prompts." + gui.promptKey));
    }
    SetWindowTextUtf8(gui.promptNote, "Editing " + gui.promptKey);
}

static void SavePrompt(Gui& gui) {
    std::string value = WindowText(gui.promptEdit);
    if (gui.promptKey == "fields" || gui.promptKey == "model_fields") {
        Json parsed;
        std::string error;
        if (!Json::Parse(value, parsed, error) || !parsed.IsObject()) {
            ErrorBox(gui.hwnd, "expected a JSON object: " + error);
            return;
        }
        if (gui.promptKey == "fields") gui.state->config.fields = parsed;
        else gui.state->config.model_fields = parsed;
    } else {
        std::string error;
        if (!SetConfigValue(gui.state->config, (gui.promptKey=="caller_instructions" || StartsWith(gui.promptKey,"harness.")) ? gui.promptKey : "prompts." + gui.promptKey, value, error)) {
            ErrorBox(gui.hwnd, error);
            return;
        }
    }
    gui.state->config.Save();
    SetWindowTextUtf8(gui.promptNote, "Saved " + gui.promptKey);
}

static void InstallCodexSkillGui(Gui& gui) {
    std::string text = BuildCodexSkill(gui.state->config);
    std::string directory = UserHome() + "\\.codex\\skills\\local-agent";
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(Utf8ToWide(directory)), ec);
    std::filesystem::path file = std::filesystem::path(Utf8ToWide(directory)) / "SKILL.md";
    if (WriteFileUtf8(file, text)) InfoBox(gui.hwnd, "Installed Codex skill at\n" + PathToUtf8(file));
    else ErrorBox(gui.hwnd, "Could not write " + PathToUtf8(file));
}

static void CreatePages(Gui& gui) {
    RECT area{};
    GetClientRect(gui.hwnd, &area);
    const int pageX = 18;
    const int pageY = 48;
    const int pageW = 880;
    const int pageH = 560;
    for (int i = 0; i < 7; ++i) {
        gui.pages[i] = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_CLIPCHILDREN,
                                       pageX, pageY, pageW, pageH, gui.hwnd, nullptr,
                                       GetModuleHandleW(nullptr), nullptr);
        SetWindowSubclass(gui.pages[i], [](HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam,
                                          UINT_PTR, DWORD_PTR) -> LRESULT {
            if (message == WM_COMMAND || message == WM_NOTIFY) {
                return SendMessageW(GetParent(hwnd), message, wParam, lParam);
            }
            return DefSubclassProc(hwnd, message, wParam, lParam);
        }, 1, 0);
    }
    HWND hp=gui.pages[6];
    MakeLabel(hp,L"Installed Harness CLI",20,40,180,24,gui.font);
    gui.harnessPath=MakeEdit(hp,200,40,540,24,ID_HARNESS_PATH,gui.font);
    MakeButton(hp,L"Browse",750,40,90,26,ID_HARNESS_BROWSE,gui.font);
    MakeLabel(hp,L"Task profile",20,90,160,24,gui.font);
    gui.harnessProfile=MakeEdit(hp,200,90,540,24,ID_HARNESS_PROFILE,gui.font);
    MakeLabel(hp,L"Launcher arguments",20,140,180,24,gui.font);
    gui.harnessArgs=MakeEdit(hp,200,140,540,24,ID_HARNESS_ARGS,gui.font);
    MakeLabel(hp,L"Reasoning effort",20,190,180,24,gui.font);
    gui.harnessEffort=MakeCombo(hp,200,190,300,240,ID_HARNESS_EFFORT,gui.font);
    for (const char* value:{"inherit","off","none","minimal","low","medium","high","xhigh","max"}) ComboAdd(gui.harnessEffort,value);
    MakeButton(hp,L"Save Harness",200,240,150,30,ID_HARNESS_SAVE,gui.font);
    MakeButton(hp,L"Import Desktop",365,240,175,30,ID_HARNESS_IMPORT,gui.font);
    MakeLabel(hp,L"Tasks launch Harness on demand. Use a headless-capable profile configured for Kobold.\n"
                   L"Effort must match a level supported by your provider/model.\n"
                   L"Full CLI: dsh-agent harness -- <dsh arguments>\n"
                   L"Prompt injection and caller instructions are editable under Prompts.",20,300,820,120,gui.font);
    SetWindowTextUtf8(gui.harnessPath,gui.state->config.harness_path);
    SetWindowTextUtf8(gui.harnessProfile,gui.state->config.harness_profile);
    SetWindowTextUtf8(gui.harnessArgs,gui.state->config.harness_args);
    ComboSelect(gui.harnessEffort,gui.state->config.harness_effort);
    CreateGeneralPage(gui);
    CreateKoboldPage(gui);
    CreateNetworkPage(gui);
    CreatePromptPage(gui);
    CreateSkillPage(gui);
    CreatePluginPage(gui);
    SwitchTab(gui, 0);
}

static void StartGuiKobold(Gui& gui, bool stop) {
    if (gui.koboldOperation.valid()) {
        if (stop) { gui.cancelKobold.store(1); gui.koboldStopPending = true; }
        return;
    }
    gui.cancelKobold.store(0);
    Config snapshot = gui.state->config;
    Logger* logger = &gui.state->logger;
    auto* cancel = &gui.cancelKobold;
    gui.koboldOperation = std::async(std::launch::async, [snapshot, logger, cancel, stop]() mutable {
        KoboldManager manager(snapshot, *logger);
        if (stop) { manager.Stop(); return std::make_pair(DWORD(0), std::string()); }
        std::string error;
        bool ok = manager.Start(error, cancel);
        DWORD pid = ok ? manager.Pid() : 0;
        if (ok) manager.Detach();
        return std::make_pair(pid, error);
    });
}

static void HandleGuiCommand(Gui& gui, int id, int notification, HWND control) {
    switch (id) {
        case ID_HARNESS_BROWSE: {
            auto path=BrowseForFile(gui.hwnd,L"Harness CLI\0*.cmd;*.exe;*.bat\0All\0*.*\0",L"Select installed dsh CLI or DeepSeek Harness.exe");
            if (!path.empty()) SetWindowTextW(gui.harnessPath,path.c_str()); break;
        }
        case ID_HARNESS_SAVE:
            gui.state->config.harness_path=WindowText(gui.harnessPath);
            gui.state->config.harness_profile=WindowText(gui.harnessProfile);
            gui.state->config.harness_args=WindowText(gui.harnessArgs);
            gui.state->config.harness_effort=ComboValue(gui.harnessEffort);
            gui.state->config.Save(); break;
        case ID_HARNESS_IMPORT: {
            std::error_code ec;
            auto importer = ExeDir() / L"dsh-desktop-import.exe";
            if (!std::filesystem::is_regular_file(importer, ec)) {
                ErrorBox(gui.hwnd, "dsh-desktop-import.exe not found next to dsh-agent.exe. Run build.ps1 first.");
                break;
            }
            std::wstring params = L"--pause";
            std::string hp = WindowText(gui.harnessPath);
            std::string prof = WindowText(gui.harnessProfile);
            if (!hp.empty()) params += L" --harness " + QuoteArg(Utf8ToWide(hp));
            if (!prof.empty()) params += L" --profile " + QuoteArg(Utf8ToWide(prof));
            if (!gui.state->config.config_path.empty()) {
                params += L" --config " + QuoteArg(gui.state->config.config_path.wstring());
            }
            ShellExecuteW(gui.hwnd, L"open", importer.c_str(), params.c_str(), ExeDir().c_str(), SW_SHOWNORMAL);
            break;
        }
        case ID_GENERAL_SAVE:
            SaveGeneral(gui);
            break;
        case ID_GENERAL_START: {
            std::string error;
            if (!gui.state->server.Start(error)) ErrorBox(gui.hwnd, error);
            RefreshStatus(gui);
            break;
        }
        case ID_GENERAL_STOP:
            gui.state->server.Stop();
            RefreshStatus(gui);
            break;
        case ID_GENERAL_BROWSE_WORKSPACE: {
            std::wstring path = BrowseForFolder(gui.hwnd, L"Select workspace");
            if (!path.empty()) SetWindowTextW(gui.workspace, path.c_str());
            break;
        }
        case ID_KOBOLD_EXE_BROWSE: {
            std::wstring path = BrowseForFile(gui.hwnd, L"Executable\0*.exe\0All\0*.*\0", L"KoboldCpp executable");
            if (!path.empty()) SetWindowTextW(gui.koboldExe, path.c_str());
            break;
        }
        case ID_KOBOLD_CONFIG_BROWSE: {
            std::wstring path = BrowseForFile(gui.hwnd, L"Kobold config\0*.kcpps;*.json;*.txt\0All\0*.*\0", L"KoboldCpp config");
            if (!path.empty()) SetWindowTextW(gui.koboldConfig, path.c_str());
            break;
        }
        case ID_KOBOLD_START:
            if (gui.koboldOperation.valid()) break;
            gui.state->config.kobold_exe = WindowText(gui.koboldExe);
            gui.state->config.kobold_config = WindowText(gui.koboldConfig);
            gui.state->config.kobold_args = WindowText(gui.koboldArgs);
            gui.state->config.kobold_host = WindowText(gui.koboldHost);
            gui.state->config.kobold_port = std::atoi(WindowText(gui.koboldPort).c_str());
            gui.state->config.kobold_auto_start = GetCheck(gui.koboldAuto);
            gui.state->config.Save();
            StartGuiKobold(gui);
            RefreshStatus(gui);
            break;
        case ID_KOBOLD_STOP:
            StartGuiKobold(gui, true);
            RefreshStatus(gui);
            break;
        case ID_MAP_ADD:
            SaveMapping(gui, false);
            break;
        case ID_MAP_UPDATE:
            SaveMapping(gui, true);
            break;
        case ID_MAP_REMOVE:
            if (gui.selectedMapping >= 0 &&
                gui.selectedMapping < static_cast<int>(gui.state->config.port_mappings.size())) {
                gui.state->config.port_mappings.erase(gui.state->config.port_mappings.begin() + gui.selectedMapping);
                gui.state->config.Save();
                ReloadMappings(gui);
                gui.selectedMapping = -1;
            }
            break;
        case ID_MAP_START: {
            std::string error;
            if (!gui.state->mapper.StartAll(error)) SetWindowTextUtf8(gui.mapStatus, error);
            else SetWindowTextUtf8(gui.mapStatus, gui.state->mapper.Status().Dump(2));
            break;
        }
        case ID_MAP_STOP:
            gui.state->mapper.StopAll();
            SetWindowTextUtf8(gui.mapStatus, "stopped");
            break;
        case ID_PROMPT_SAVE:
            SavePrompt(gui);
            break;
        case ID_PROMPT_CODEX:
            InstallCodexSkillGui(gui);
            break;
        case ID_SKILL_SAVE: {
            std::string error;
            if (!gui.state->skills.Save(WindowText(gui.skillName), WindowText(gui.skillDesc),
                                        WindowText(gui.skillBody), error)) {
                ErrorBox(gui.hwnd, error);
            } else {
                ReloadSkillList(gui);
                SetWindowTextUtf8(gui.skillNote, "Saved");
            }
            break;
        }
        case ID_SKILL_DELETE: {
            std::string error;
            if (!gui.state->skills.Remove(WindowText(gui.skillName), error)) ErrorBox(gui.hwnd, error);
            else ReloadSkillList(gui);
            break;
        }
        case ID_SKILL_RELOAD:
            ReloadSkillList(gui);
            break;
        case ID_SKILL_FOLDER:
            ShellExecuteW(nullptr, L"open", gui.state->skills.Dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case ID_PLUGIN_ADD: {
            std::wstring path = BrowseForFile(gui.hwnd, L"Plugin manifest\0*.json\0All\0*.*\0", L"Add plugin");
            if (!path.empty()) {
                std::string error;
                if (!gui.state->plugins.Add(std::filesystem::path(path), error)) ErrorBox(gui.hwnd, error);
                else ReloadPluginList(gui);
            }
            break;
        }
        case ID_PLUGIN_REMOVE: {
            int index = static_cast<int>(SendMessageW(gui.pluginList, LB_GETCURSEL, 0, 0));
            auto all = gui.state->plugins.All();
            if (index >= 0 && index < static_cast<int>(all.size())) {
                std::string error;
                if (!gui.state->plugins.Remove(all[index].name, error)) ErrorBox(gui.hwnd, error);
                else ReloadPluginList(gui);
            }
            break;
        }
        case ID_PLUGIN_RELOAD:
            ReloadPluginList(gui);
            break;
        case ID_PLUGIN_FOLDER:
            ShellExecuteW(nullptr, L"open", gui.state->plugins.Dir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        default:
            break;
    }
    (void)notification;
    (void)control;
}

static LRESULT CALLBACK GuiWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    Gui* gui = reinterpret_cast<Gui*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        gui = reinterpret_cast<Gui*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(gui));
    }
    if (!gui) return DefWindowProcW(hwnd, message, wParam, lParam);

    switch (message) {
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int notification = HIWORD(wParam);
            HWND control = reinterpret_cast<HWND>(lParam);
            if (id == ID_TAB) break;
            if (id == ID_MAP_LIST && notification == LBN_SELCHANGE) {
                int index = static_cast<int>(SendMessageW(gui->mapList, LB_GETCURSEL, 0, 0));
                ShowMapping(*gui, index);
            } else if (id == ID_SKILL_LIST && notification == LBN_SELCHANGE) {
                int index = static_cast<int>(SendMessageW(gui->skillList, LB_GETCURSEL, 0, 0));
                ShowSkill(*gui, index);
            } else if (id == ID_PLUGIN_LIST && notification == LBN_SELCHANGE) {
                int index = static_cast<int>(SendMessageW(gui->pluginList, LB_GETCURSEL, 0, 0));
                ShowPlugin(*gui, index);
            } else if (id == ID_PROMPT_COMBO && notification == CBN_SELCHANGE) {
                LoadPrompt(*gui);
            } else {
                HandleGuiCommand(*gui, id, notification, control);
            }
            break;
        }
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->idFrom == ID_TAB && header->code == TCN_SELCHANGE) {
                int index = TabCtrl_GetCurSel(gui->tabs);
                SwitchTab(*gui, index);
            }
            break;
        }
        case WM_TIMER:
            RefreshStatus(*gui);
            break;
        case WM_CLOSE:
            gui->cancelKobold.store(gui->state->config.stop_kobold_on_exit ? 1 : 2);
            if (gui->koboldOperation.valid()) {
                auto result = gui->koboldOperation.get();
                gui->state->kobold.Adopt(result.first);
            }
            gui->state->server.Stop();
            gui->state->mapper.StopAll();
            if (gui->state->config.stop_kobold_on_exit && gui->state->kobold.IsOwned()) {
                gui->state->kobold.Stop();
            }
            DestroyWindow(hwnd);
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            break;
        default:
            return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return 0;
}

static int RunGui(Config& config, Logger& logger) {
    logger.Info("GUI starting");
    FreeConsole();
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_TAB_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&controls);

    GuiState state(config, logger);
    Gui gui;
    gui.state = &state;
    gui.font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    gui.mono = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           FIXED_PITCH | FF_MODERN, L"Consolas");

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = GuiWindowProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = L"LocalAgentConfigWindow";
    if (!RegisterClassExW(&windowClass)) { logger.Error("GUI RegisterClass failed"); return 1; }

    gui.hwnd = CreateWindowExW(0, windowClass.lpszClassName, L"Local Agent — configuration",
                               WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                               CW_USEDEFAULT, CW_USEDEFAULT, 940, 700,
                               nullptr, nullptr, windowClass.hInstance, &gui);
    if (!gui.hwnd) { logger.Error("GUI CreateWindow failed"); return 1; }

    gui.tabs = CreateWindowExW(0, WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                               10, 10, 910, 630, gui.hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_TAB)),
                               GetModuleHandleW(nullptr), nullptr);
    SendMessageW(gui.tabs, WM_SETFONT, reinterpret_cast<WPARAM>(gui.font), TRUE);
    AddTab(gui.tabs, 0, L"General");
    AddTab(gui.tabs, 1, L"Kobold");
    AddTab(gui.tabs, 2, L"Network");
    AddTab(gui.tabs, 3, L"Prompts");
    AddTab(gui.tabs, 4, L"Skills");
    AddTab(gui.tabs, 5, L"Plugins");
    AddTab(gui.tabs, 6, L"Harness");

    CreatePages(gui);
    LoadGeneral(gui);
    LoadKoboldFields(gui);
    ReloadMappings(gui);
    ReloadSkillList(gui);
    ReloadPluginList(gui);
    ComboSelect(gui.promptCombo, gui.promptKey);
    LoadPrompt(gui);
    RefreshStatus(gui);

    int startTab = 0;
    if (const char* tab = std::getenv("LOCAL_AGENT_GUI_TAB")) startTab = std::atoi(tab);
    startTab = std::max(0, std::min(6, startTab));
    TabCtrl_SetCurSel(gui.tabs, startTab);
    SwitchTab(gui, startTab);

    ShowWindow(gui.hwnd, SW_SHOW);
    UpdateWindow(gui.hwnd);
    SetTimer(gui.hwnd, 1, 1000, nullptr);

    if (config.auto_start_server) {
        std::string error;
        if (!state.server.Start(error)) {
            SetWindowTextUtf8(gui.generalStatus, "Server not started: " + error);
        }
    }

    if (config.kobold_auto_start) StartGuiKobold(gui);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    KillTimer(gui.hwnd, 1);
    DeleteObject(gui.font);
    DeleteObject(gui.mono);
    return 0;
}

} // namespace la

int wmain(int argc, wchar_t** argv) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        std::cerr << "WSAStartup failed\n";
        return 1;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetConsoleCtrlHandler(la::ConsoleControlHandler, TRUE);
    int result = la::RunCli(argc, argv);
    CoUninitialize();
    WSACleanup();
    return result;
}








