// Recycle Cleaner | C++17 | Windows 10/11
// MSVC: cl /std:c++17 /EHsc /W4 /utf-8 recycle_cleaner.cpp /link Advapi32.lib
// Portable parser tests: g++ -std=c++17 -DRECYCLE_SELF_TEST recycle_cleaner.cpp -o recycle_tests

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>
#include <utility>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace recycle {
using Bytes = std::vector<std::uint8_t>;
constexpr std::uint64_t ticks_per_day = 864000000000ULL;
constexpr std::uint64_t earliest_time = 127805472000000000ULL; // 2006-01-01 UTC
constexpr std::size_t max_metadata = 28 + 2 * 32768;

constexpr bool default_apply = false;
struct Options { unsigned days = 60; bool apply = default_apply; bool help = false; };

std::optional<Options> parse_args(const std::vector<std::wstring>& args) {
    Options result;
    bool have_days = false, have_mode = false;
    if (args.size() == 1 && (args[0] == L"--help" || args[0] == L"-h")) {
        result.help = true;
        return result;
    }
    for (const auto& arg : args) {
        if (arg == L"--dry-run" || arg == L"--apply") {
            if (have_mode) return std::nullopt;
            have_mode = true;
            result.apply = arg == L"--apply";
        } else {
            if (have_days || arg.empty()) return std::nullopt;
            unsigned n = 0;
            for (wchar_t ch : arg) {
                if (ch < L'0' || ch > L'9') return std::nullopt;
                const unsigned digit = static_cast<unsigned>(ch - L'0');
                if (n > (36500U - digit) / 10U) return std::nullopt;
                n = n * 10U + digit;
            }
            if (n == 0) return std::nullopt;
            result.days = n;
            have_days = true;
        }
    }
    return result;
}

bool safe_component(std::wstring_view name) {
    return !name.empty() && name != L"." && name != L".." &&
        name.size() <= 255 && name.find_first_of(L"\\/:") == std::wstring_view::npos &&
        name.find(L'\0') == std::wstring_view::npos;
}

bool index_name(std::wstring_view name) {
    if (!safe_component(name) || name.size() < 8 || name.substr(0, 2) != L"$I") return false;
    for (std::size_t i = 2; i < 8; ++i) {
        const auto ch = name[i];
        if (!((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
              (ch >= L'0' && ch <= L'9'))) return false;
    }
    return name.size() == 8 || name[8] == L'.';
}

std::uint64_t read_le(const Bytes& bytes, std::size_t offset, unsigned width) {
    std::uint64_t value = 0;
    for (unsigned i = 0; i < width; ++i)
        value |= std::uint64_t(bytes[offset + i]) << (8U * i);
    return value;
}

struct Metadata { std::uint64_t deleted; std::uint64_t original_size; std::u16string original_path; };

std::optional<Metadata> parse_metadata(const Bytes& bytes) {
    if (bytes.size() < 24 || bytes.size() > max_metadata) return std::nullopt;
    const auto version = read_le(bytes, 0, 8);
    std::size_t start = 0, count = 0;
    if (version == 1) {
        if (bytes.size() != 544) return std::nullopt;
        start = 24;
        count = 260;
    } else if (version == 2) {
        if (bytes.size() < 28) return std::nullopt;
        start = 28;
        const auto declared = read_le(bytes, 24, 4);
        if (declared == 0 || declared > 32768 || bytes.size() != start + 2 * declared)
            return std::nullopt;
        count = static_cast<std::size_t>(declared);
    } else return std::nullopt;

    std::u16string path;
    bool terminated = false;
    for (std::size_t i = 0; i < count; ++i) {
        auto ch = static_cast<char16_t>(read_le(bytes, start + 2 * i, 2));
        if (ch == 0) {
            if (version == 2 && i != count - 1) return std::nullopt;
            terminated = true;
            break;
        }
        path.push_back(ch);
    }
    if (!terminated || path.size() < 3) return std::nullopt;
    // The stored path is display-only. Require an absolute DOS or UNC path.
    const bool dos = ((path[0] >= u'A' && path[0] <= u'Z') ||
                      (path[0] >= u'a' && path[0] <= u'z')) &&
                     path[1] == u':' && path[2] == u'\\';
    const bool unc = path[0] == u'\\' && path[1] == u'\\';
    if (!dos && !unc) return std::nullopt;
    const auto deleted = read_le(bytes, 16, 8);
    if (deleted < earliest_time) return std::nullopt;
    return Metadata{deleted, read_le(bytes, 8, 8), std::move(path)};
}

bool expired(std::uint64_t deleted, std::uint64_t now, unsigned days) {
    return days > 0 && days <= 36500 && deleted >= earliest_time && deleted < now &&
        now - deleted > std::uint64_t(days) * ticks_per_day;
}
} // namespace recycle

#ifdef RECYCLE_SELF_TEST
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <random>
int main() {
    using namespace recycle;
    auto put = [](Bytes& b, std::size_t o, std::uint64_t v, unsigned n) {
        for (unsigned i = 0; i < n; ++i) b[o+i] = static_cast<std::uint8_t>(v >> (8*i));
    };
    const auto now = earliest_time + 1000 * ticks_per_day;
    const auto old = now - 61 * ticks_per_day;
    const std::u16string path = u"F:\\data\\sample.txt";
    Bytes v1(544), v2(28 + 2 * (path.size()+1));
    for (auto* b : {&v1, &v2}) {
        bool modern = b == &v2;
        put(*b, 0, modern ? 2 : 1, 8);
        put(*b, 8, 123, 8);
        put(*b, 16, old, 8);
        if (modern) put(*b, 24, path.size()+1, 4);
        for (std::size_t i = 0; i < path.size(); ++i)
            put(*b, (modern ? 28 : 24) + 2*i, path[i], 2);
        auto m = parse_metadata(*b);
        assert(m && m->deleted == old && m->original_size == 123 && m->original_path == path);
        for (std::size_t len = 0; len < b->size(); ++len)
            assert(!parse_metadata(Bytes(b->begin(), b->begin()+len)));
    }
    assert(expired(old, now, 60));
    assert(!expired(now-60*ticks_per_day, now, 60));
    assert(expired(now-60*ticks_per_day-1, now, 60));
    assert(!expired(now-59*ticks_per_day, now, 60));
    assert(!expired(now+1, now, 60));
    assert(!expired(0, now, 60));
    assert(!expired(old, now, 0));
    assert(!expired(old, now, 36501));
    auto b = v2; b[0] = 3; assert(!parse_metadata(b));
    b = v2; b[24] = 0; assert(!parse_metadata(b));
    b = v2; b[b.size()-2] = 'X'; assert(!parse_metadata(b));
    b = v2; b[28] = 'X'; b[30] = 'Y'; assert(!parse_metadata(b));
    b = v2; put(b, 16, 0, 8); assert(!parse_metadata(b));
    assert(parse_args({})->days == 60 && parse_args({})->apply == default_apply);
    assert(parse_args({L"90"})->days == 90 && parse_args({L"90"})->apply == default_apply);
    assert(parse_args({L"60", L"--dry-run"}) && !parse_args({L"60", L"--dry-run"})->apply);
    assert(parse_args({L"90", L"--apply"})->apply && parse_args({L"90", L"--apply"})->days == 90);
    for (auto invalid : {L"0", L"-1", L"+1", L"36501", L"999999999999999999", L"2.5", L"--unknown", L""})
        assert(!parse_args({invalid}));
    assert(!parse_args({L"60", L"90"}));
    assert(!parse_args({L"--apply", L"--dry-run"}));
    assert(!parse_args({L"--apply", L"--apply"}));
    assert(index_name(L"$IABC123.txt") && index_name(L"$IABC123"));
    assert(!index_name(L"$RABC123.txt") && !index_name(L"$IABC123\\.."));
    assert(!index_name(L"$IABC123.txt:stream") && !index_name(L"$IABC1234"));
    assert(!safe_component(L"..") && !safe_component(L"C:\\test"));
    std::mt19937 rng(1234);
    for (unsigned i = 0; i < 20000; ++i) {
        Bytes noise(rng()%1000);
        for (auto& x : noise) x = static_cast<std::uint8_t>(rng());
        (void)parse_metadata(noise);
    }
    std::cout << "Parser, argument, time boundary and malformed input tests passed.\n";
}
#else

#ifndef _WIN32
#error Build this application on Windows; use RECYCLE_SELF_TEST for portable tests.
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <sddl.h>
#include <fcntl.h>
#include <io.h>
#include <cstddef>
#include <cstring>
#include <cstdio>
#include <cwchar>
#include <map>
#include <memory>
#include <system_error>

#ifdef _MSC_VER
#pragma comment(lib, "Advapi32.lib")
#endif

namespace {
using recycle::Options;
struct Failure { std::wstring action; DWORD code; };
[[noreturn]] void fail(std::wstring action, DWORD code = GetLastError()) {
    throw Failure{std::move(action), code};
}
struct Handle {
    HANDLE h = INVALID_HANDLE_VALUE;
    Handle() = default;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    Handle(Handle&& other) noexcept : h(std::exchange(other.h, INVALID_HANDLE_VALUE)) {}
    Handle& operator=(Handle&& other) noexcept {
        if (this != &other) { reset(); h = std::exchange(other.h, INVALID_HANDLE_VALUE); }
        return *this;
    }
    ~Handle() { reset(); }
    void reset() noexcept { if (h != INVALID_HANDLE_VALUE && h != nullptr) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
    HANDLE get() const { return h; }
};

// Escape control characters in paths before printing them to a terminal or log.
std::wstring display(std::wstring_view value) {
    std::wstring out;
    const wchar_t* hex = L"0123456789ABCDEF";
    for (wchar_t ch : value) {
        unsigned n = static_cast<unsigned>(ch);
        if (n < 32 || (n >= 127 && n <= 159) || (n >= 0x202A && n <= 0x202E) ||
            (n >= 0x2066 && n <= 0x2069)) {
            out += L"\\u";
            for (int shift = 12; shift >= 0; shift -= 4) out += hex[(n >> shift) & 15];
        } else out += ch;
    }
    return out;
}
std::wstring join(std::wstring_view base, std::wstring_view name) {
    std::wstring result(base);
    if (!result.empty() && result.back() != L'\\') result += L'\\';
    result += name;
    return result;
}

void require_admin_and_privileges(bool apply) {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_ADJUST_PRIVILEGES, &raw)) fail(L"OpenProcessToken");
    Handle token(raw);
    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    if (!GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &returned))
        fail(L"GetTokenInformation");
    if (!elevation.TokenIsElevated) fail(L"Run from an elevated administrator console", ERROR_ELEVATION_REQUIRED);
    auto enable = [&](const wchar_t* name) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        if (!LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid)) fail(name);
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        SetLastError(ERROR_SUCCESS);
        if (!AdjustTokenPrivileges(token.get(), FALSE, &tp, 0, nullptr, nullptr)) fail(name);
        const DWORD error = GetLastError();
        if (error != ERROR_SUCCESS) fail(name, error);
    };
    enable(L"SeBackupPrivilege");
    if (apply) enable(L"SeRestorePrivilege");
}

// Open one component relative to an already-open directory. Never resolve a
// reparse point; never open the original path found in the metadata.
class RelativeOpen {
    using NtCreate = NTSTATUS (NTAPI*)(PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES,
        PIO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
    using ToDos = ULONG (NTAPI*)(NTSTATUS);
    NtCreate create_;
    ToDos to_dos_;
public:
    RelativeOpen() {
        HMODULE mod = GetModuleHandleW(L"ntdll.dll");
        if (!mod) fail(L"GetModuleHandleW");
        create_ = reinterpret_cast<NtCreate>(GetProcAddress(mod, "NtCreateFile"));
        to_dos_ = reinterpret_cast<ToDos>(GetProcAddress(mod, "RtlNtStatusToDosError"));
        if (!create_ || !to_dos_) fail(L"Resolve NT file APIs", ERROR_PROC_NOT_FOUND);
    }
    Handle operator()(HANDLE parent, const std::wstring& name, bool deleting, bool case_insensitive = false) const {
        if (!recycle::safe_component(name)) fail(L"Invalid filename component", ERROR_INVALID_NAME);
        UNICODE_STRING us{};
        us.Length = static_cast<USHORT>(name.size() * sizeof(wchar_t));
        us.MaximumLength = us.Length;
        us.Buffer = const_cast<PWSTR>(name.data());
        OBJECT_ATTRIBUTES oa{};
        oa.Length = sizeof(oa); oa.RootDirectory = parent; oa.ObjectName = &us;
        if (case_insensitive) oa.Attributes = 0x40; // OBJ_CASE_INSENSITIVE
        // The exact name from directory enumeration is used for each child.
        IO_STATUS_BLOCK ios{};
        HANDLE raw = nullptr;
        const ACCESS_MASK access = FILE_READ_DATA | FILE_READ_ATTRIBUTES | SYNCHRONIZE |
            (deleting ? DELETE | FILE_WRITE_ATTRIBUTES : 0);
        constexpr ULONG file_open = 1;
        constexpr ULONG synchronous_nonalert = 0x20;
        constexpr ULONG backup_intent = 0x4000;
        constexpr ULONG open_reparse_point = 0x00200000;
        const NTSTATUS status = create_(&raw, access, &oa, &ios, nullptr, 0,
            FILE_SHARE_READ, file_open, synchronous_nonalert | backup_intent | open_reparse_point,
            nullptr, 0);
        if (status < 0) fail(L"Open " + display(name), to_dos_(status));
        if (!raw || raw == INVALID_HANDLE_VALUE) fail(L"Invalid file handle", ERROR_INVALID_HANDLE);
        return Handle(raw);
    }
};

struct Entry { std::wstring name; DWORD attributes; std::uint64_t id; };
struct FileInfo { DWORD attributes; DWORD links; std::uint64_t id; };
FileInfo info(HANDLE handle) {
    BY_HANDLE_FILE_INFORMATION fi{};
    if (!GetFileInformationByHandle(handle, &fi)) fail(L"GetFileInformationByHandle");
    return {fi.dwFileAttributes, fi.nNumberOfLinks,
        (std::uint64_t(fi.nFileIndexHigh) << 32) | fi.nFileIndexLow};
}
bool directory(DWORD a) { return (a & FILE_ATTRIBUTE_DIRECTORY) != 0; }
bool reparse(DWORD a) { return (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0; }
bool normal_directory(DWORD a) { return directory(a) && !reparse(a); }
void validate_entry(HANDLE h, const Entry& e) {
    const auto actual = info(h);
    constexpr DWORD types = FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT;
    if ((actual.attributes & types) != (e.attributes & types) ||
        (e.id != 0 && actual.id != e.id))
        fail(L"Directory entry changed: " + display(e.name), ERROR_INVALID_DATA);
}
std::vector<Entry> list_directory(HANDLE h) {
    if (!normal_directory(info(h).attributes)) fail(L"Expected a normal directory", ERROR_INVALID_DATA);
    std::vector<Entry> entries;
    // Alignment is needed for FILE_ID_BOTH_DIR_INFO records.
    alignas(FILE_ID_BOTH_DIR_INFO) unsigned char buf[65536];
    bool first = true;
    for (;;) {
        std::memset(buf, 0, sizeof(buf));
        if (!GetFileInformationByHandleEx(h, first ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo,
                                         buf, sizeof(buf))) {
            DWORD err = GetLastError();
            if (err == ERROR_NO_MORE_FILES || err == ERROR_HANDLE_EOF) break;
            fail(L"Enumerate directory", err);
        }
        first = false;
        std::size_t offset = 0;
        constexpr auto header = offsetof(FILE_ID_BOTH_DIR_INFO, FileName);
        for (;;) {
            if (offset > sizeof(buf) - header || offset % alignof(FILE_ID_BOTH_DIR_INFO) != 0)
                fail(L"Invalid directory record offset", ERROR_INVALID_DATA);
            auto* record = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buf + offset);
            const std::size_t len = record->FileNameLength;
            if (len == 0 || len % sizeof(wchar_t) || len > sizeof(buf) - offset - header)
                fail(L"Invalid directory record length", ERROR_INVALID_DATA);
            std::wstring name(record->FileName, len / sizeof(wchar_t));
            if (name != L"." && name != L"..") {
                if (!recycle::safe_component(name)) fail(L"Invalid directory component", ERROR_INVALID_DATA);
                entries.push_back({std::move(name), record->FileAttributes,
                    static_cast<std::uint64_t>(record->FileId.QuadPart)});
            }
            const std::size_t next = record->NextEntryOffset;
            if (!next) break;
            if (next < header + len || next > sizeof(buf) - offset - header)
                fail(L"Invalid next directory record", ERROR_INVALID_DATA);
            offset += next;
        }
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
    for (std::size_t i = 1; i < entries.size(); ++i)
        if (entries[i-1].name == entries[i].name) fail(L"Duplicate directory entries", ERROR_INVALID_DATA);
    return entries;
}

bool valid_sid(const std::wstring& name) {
    if (name.rfind(L"S-1-", 0) != 0) return false;
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(name.c_str(), &sid)) return false;
    struct LocalFreeDeleter { void operator()(void* p) const { if (p) LocalFree(p); } };
    std::unique_ptr<void, LocalFreeDeleter> sid_owner(sid);
    LPWSTR canonical = nullptr;
    if (!IsValidSid(sid) || !ConvertSidToStringSidW(sid, &canonical)) return false;
    std::unique_ptr<void, LocalFreeDeleter> canonical_owner(canonical);
    return name == canonical;
}

std::optional<recycle::Metadata> load_metadata(HANDLE h) {
    const auto fi = info(h);
    if (directory(fi.attributes) || reparse(fi.attributes) || fi.links != 1) return std::nullopt;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size)) fail(L"Get metadata size");
    if (size.QuadPart < 24 || size.QuadPart > static_cast<LONGLONG>(recycle::max_metadata)) return std::nullopt;
    recycle::Bytes data(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0;
    if (!ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &read, nullptr)) fail(L"Read metadata");
    if (read != data.size()) return std::nullopt;
    return recycle::parse_metadata(data);
}

std::uint64_t current_time() {
    FILETIME ft{};
    GetSystemTimePreciseAsFileTime(&ft);
    return (std::uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}
std::wstring time_string(std::uint64_t t) {
    FILETIME ft{static_cast<DWORD>(t), static_cast<DWORD>(t >> 32)};
    SYSTEMTIME st{};
    if (!FileTimeToSystemTime(&ft, &st)) return L"invalid";
    wchar_t buffer[64];
    swprintf(buffer, 64, L"%04u-%02u-%02u %02u:%02u:%02u UTC",
        unsigned(st.wYear), unsigned(st.wMonth), unsigned(st.wDay),
        unsigned(st.wHour), unsigned(st.wMinute), unsigned(st.wSecond));
    return buffer;
}

struct Node { Handle handle; std::wstring name; DWORD attributes; };
// Keep all handles until preflight is complete. Nodes are emitted in postorder.
// Directory links and every other reparse point are leaves.
void prepare_tree(const RelativeOpen& open, Handle h, std::wstring name, bool apply,
                  std::vector<Node>& postorder, unsigned depth = 0) {
    constexpr unsigned max_depth = 512;
    if (depth > max_depth) fail(L"Directory nesting exceeds safety limit", ERROR_DIRECTORY);
    const auto attrs = info(h.get()).attributes;
    if (normal_directory(attrs)) {
        for (const auto& entry : list_directory(h.get())) {
            auto child = open(h.get(), entry.name, apply);
            validate_entry(child.get(), entry);
            prepare_tree(open, std::move(child), join(name, entry.name), apply, postorder, depth + 1);
        }
    }
    postorder.push_back({std::move(h), std::move(name), attrs});
}

// Set disposition on the opened object, never on a path assembled from metadata.
void remove_opened(Handle& h) {
    // FileDispositionInfoEx, supported on current Windows 10/11.
    struct DispositionEx { DWORD Flags; } disposition{0x1 | 0x2 | 0x10};
    if (!SetFileInformationByHandle(h.get(), FileDispositionInfoEx,
                                    &disposition, sizeof(disposition))) {
        const DWORD err = GetLastError();
        if (err != ERROR_INVALID_PARAMETER && err != ERROR_INVALID_FUNCTION && err != ERROR_NOT_SUPPORTED)
            fail(L"SetFileInformationByHandle (extended disposition)", err);
        FILE_DISPOSITION_INFO legacy{};
        legacy.DeleteFile = TRUE;
        if (!SetFileInformationByHandle(h.get(), FileDispositionInfo, &legacy, sizeof(legacy)))
            fail(L"SetFileInformationByHandle (disposition)");
    }
    h.reset();
}

struct Counts { std::uint64_t volumes = 0, bins = 0, users = 0, candidates = 0,
    completed = 0, recent = 0, skipped = 0, errors = 0, objects_deleted = 0; };
class Cleaner {
    Options options_;
    RelativeOpen open_;
    std::uint64_t now_ = current_time();
    Counts counts_;
    void report(const std::wstring& where, const Failure& error) {
        ++counts_.errors;
        std::wcerr << L"[ERROR] " << display(where) << L" | " << error.action
                   << L" | Win32=" << error.code << L"\n";
    }
    void skip(const std::wstring& where, const wchar_t* reason) {
        ++counts_.skipped;
        std::wcout << L"[SKIP] " << display(where) << L" | " << reason << L"\n";
    }
    void process_user(HANDLE user, const std::wstring& path) {
        ++counts_.users;
        auto entries = list_directory(user);
        std::map<std::wstring, const Entry*> lookup;
        for (const auto& e : entries) lookup.emplace(e.name, &e);
        for (const auto& e : entries) {
            if (e.name.rfind(L"$R", 0) == 0) {
                auto index_name = e.name; index_name[1] = L'I';
                if (recycle::index_name(index_name) && lookup.find(index_name) == lookup.end())
                    skip(join(path, e.name), L"Matching $I entry is absent; deletion time is unknown");
            }
            if (!recycle::index_name(e.name)) {
                if (e.name.rfind(L"$I", 0) == 0)
                    skip(join(path, e.name), L"Unrecognized index filename");
                continue;
            }
            const auto index_path = join(path, e.name);
            if (directory(e.attributes) || reparse(e.attributes)) { skip(index_path, L"Index is not a regular file"); continue; }
            try {
                auto index = open_(user, e.name, options_.apply);
                validate_entry(index.get(), e);
                auto metadata = load_metadata(index.get());
                if (!metadata || metadata->deleted > now_) { skip(index_path, L"Invalid metadata or deletion time"); continue; }
                if (!recycle::expired(metadata->deleted, now_, options_.days)) { ++counts_.recent; continue; }
                auto data_name = e.name; data_name[1] = L'R';
                auto match = lookup.find(data_name);
                if (match == lookup.end()) { skip(index_path, L"Matching $R entry is absent"); continue; }
                const auto data_path = join(path, data_name);
                ++counts_.candidates;
                const std::wstring original(metadata->original_path.begin(), metadata->original_path.end());
                std::wcout << (options_.apply ? L"[CANDIDATE] " : L"[DRY-RUN] ")
                    << time_string(metadata->deleted) << L" | " << metadata->original_size << L" bytes | "
                    << display(original) << L"\n  $I: " << display(index_path)
                    << L"\n  $R: " << display(data_path) << L"\n";
                auto data = open_(user, data_name, options_.apply);
                validate_entry(data.get(), *match->second);
                std::vector<Node> plan;
                prepare_tree(open_, std::move(data), data_path, options_.apply, plan);
                if (!options_.apply) {
                    std::wcout << L"  Would delete " << plan.size()+1 << L" filesystem entries.\n";
                    ++counts_.completed;
                    continue;
                }
                // If any deletion fails, retain the index. The next run can retry
                // remaining contents. Recycle Bin operations are not transactional.
                for (auto& node : plan) {
                    try { remove_opened(node.handle); ++counts_.objects_deleted; }
                    catch (const Failure& error) { report(node.name, error); throw Failure{L"Data deletion incomplete; index retained", error.code}; }
                }
                remove_opened(index);
                ++counts_.objects_deleted;
                ++counts_.completed;
                std::wcout << L"[DELETED] " << display(data_path) << L"\n";
            } catch (const Failure& error) { report(index_path, error); }
        }
    }
    void process_volume(const std::wstring& volume) {
        const UINT type = GetDriveTypeW(volume.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) return;
        process_root(volume);
    }
    void process_root(const std::wstring& volume) {
        ++counts_.volumes;
        std::wcout << L"[VOLUME] " << display(volume) << L"\n";
        Handle root(CreateFileW(volume.c_str(), FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (root.get() == INVALID_HANDLE_VALUE) fail(L"Open volume root");
        if (!normal_directory(info(root.get()).attributes)) fail(L"Volume root is not a normal directory", ERROR_INVALID_DATA);
        Handle bin;
        try { bin = open_(root.get(), L"$Recycle.Bin", false, true); }
        catch (const Failure& error) {
            if (error.code == ERROR_FILE_NOT_FOUND || error.code == ERROR_PATH_NOT_FOUND) return;
            throw;
        }
        const auto bin_path = join(volume, L"$Recycle.Bin");
        if (!normal_directory(info(bin.get()).attributes)) { skip(bin_path, L"Recycle Bin is not a normal directory"); return; }
        ++counts_.bins;
        for (const auto& user : list_directory(bin.get())) {
            if (!valid_sid(user.name)) continue;
            const auto user_path = join(bin_path, user.name);
            if (!normal_directory(user.attributes)) { skip(user_path, L"SID entry is not a normal directory"); continue; }
            try {
                auto handle = open_(bin.get(), user.name, false);
                validate_entry(handle.get(), user);
                process_user(handle.get(), user_path);
            } catch (const Failure& error) { report(user_path, error); }
        }
    }
public:
    explicit Cleaner(Options options) : options_(options) {}
#ifdef RECYCLE_INTEGRATION_TEST
    int run_test_roots(const std::vector<std::wstring>& roots) {
        if (now_ < recycle::earliest_time) fail(L"Invalid system clock", ERROR_INVALID_DATA);
        for (const auto& root : roots) {
            try { process_root(root); }
            catch (const Failure& error) { report(root, error); }
        }
        return counts_.errors || counts_.skipped ? 1 : 0;
    }
#endif
    int run() {
        if (now_ < recycle::earliest_time) fail(L"Invalid system clock", ERROR_INVALID_DATA);
        std::wcout << L"Mode: " << (options_.apply ? L"APPLY (permanent deletion)" : L"DRY-RUN (no deletion)")
                   << L" | Retention: " << options_.days << L" days | Now: " << time_string(now_) << L"\n";
        wchar_t name[MAX_PATH]{};
        HANDLE search = FindFirstVolumeW(name, MAX_PATH);
        if (search == INVALID_HANDLE_VALUE) fail(L"FindFirstVolumeW");
        struct VolumeGuard { HANDLE h; ~VolumeGuard() { FindVolumeClose(h); } } guard{search};
        for (;;) {
            const std::wstring volume(name);
            try { process_volume(volume); }
            catch (const Failure& error) { report(volume, error); }
            if (!FindNextVolumeW(search, name, MAX_PATH)) {
                DWORD error = GetLastError();
                if (error != ERROR_NO_MORE_FILES) report(L"Volume enumeration", {L"FindNextVolumeW", error});
                break;
            }
        }
        std::wcout << L"\nSummary: volumes=" << counts_.volumes << L", bins=" << counts_.bins
                   << L", users=" << counts_.users << L", candidates=" << counts_.candidates
                   << (options_.apply ? L", deleted_pairs=" : L", previewed_pairs=") << counts_.completed
                   << L", within_retention=" << counts_.recent << L", skipped=" << counts_.skipped
                   << L", errors=" << counts_.errors << L", deleted_objects=" << counts_.objects_deleted << L"\n";
        return counts_.errors || counts_.skipped ? 1 : 0;
    }
};
void usage() {
    std::wcout << L"Usage: recycle_cleaner.exe [days] [--dry-run | --apply]\n"
        L"  days: 1 to 36500 (default: 60).\n"
        L"  --dry-run: read-only preview.\n"
        L"  --apply: permanently delete expired recycle bin entries.\n"
        L"  Default mode: " << (recycle::default_apply ? L"apply" : L"dry-run") << L".\n"
        L"  Run from an elevated administrator console.\n";
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    _setmode(_fileno(stdout), _O_U16TEXT);
    _setmode(_fileno(stderr), _O_U16TEXT);
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    auto options = recycle::parse_args(args);
    if (!options) { usage(); return 2; }
    if (options->help) { usage(); return 0; }
    try {
        require_admin_and_privileges(options->apply);
        return Cleaner(*options).run();
    } catch (const Failure& error) {
        std::wcerr << L"[FATAL] " << error.action << L" | Win32=" << error.code << L"\n";
    } catch (const std::exception&) {
        std::wcerr << L"[FATAL] Unexpected runtime error. Execution stopped.\n";
    }
    return 2;
}
#endif
