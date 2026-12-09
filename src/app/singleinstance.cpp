#include "app/singleinstance.h"

#include <windows.h>
#include <sddl.h>

#include <algorithm>
#include <chrono>
#include <unordered_set>

// One named pipe per user and verb. The process that wins a per-user mutex
// listens on it; the others connect and write their paths (UTF-16, one per
// line). The pipe accepts only the current user and no remote clients.
namespace {
using Clock = std::chrono::steady_clock;
constexpr int kQuietMs = 600;   // stop collecting after this long without a new path
constexpr int kMaximumMs = 8000;
constexpr int kConnectMs = 2000; // a client keeps trying while the collector serves others

int millisecondsSince(Clock::time_point start)
{
    return int(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

std::wstring userSid()
{
    std::wstring sid;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return sid;
    BYTE buffer[256];
    DWORD size = 0;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size)) {
        wchar_t *text = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer)->User.Sid, &text)) {
            sid = text;
            LocalFree(text);
        }
    }
    CloseHandle(token);
    return sid;
}

struct Channel {
    std::wstring sid;
    std::wstring pipe;
    std::wstring mutex;
};

Channel channelFor(const std::wstring &verb)
{
    Channel c;
    c.sid = userSid();
    c.pipe = L"\\\\.\\pipe\\Vyra-collect-" + c.sid + L'-' + verb;
    c.mutex = L"Local\\Vyra-collect-" + c.sid + L'-' + verb;
    return c;
}

bool sendToCollector(const Channel &channel, const std::vector<std::wstring> &paths)
{
    const auto start = Clock::now();
    HANDLE pipe = INVALID_HANDLE_VALUE;
    for (;;) {
        pipe = CreateFileW(channel.pipe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        // Busy: the collector is reading another process's paths.
        if (GetLastError() != ERROR_PIPE_BUSY || millisecondsSince(start) > kConnectMs) return false;
        WaitNamedPipeW(channel.pipe.c_str(), 200);
    }
    std::wstring data;
    for (const std::wstring &p : paths) data += p + L'\n';
    DWORD written = 0;
    // FlushFileBuffers returns once the collector has read everything, and
    // fails when it closed the pipe without reading (it had just stopped
    // collecting): then this process does its own paths.
    const bool ok = WriteFile(pipe, data.data(), DWORD(data.size() * sizeof(wchar_t)), &written, nullptr) &&
                    written == data.size() * sizeof(wchar_t) && FlushFileBuffers(pipe);
    CloseHandle(pipe);
    return ok;
}

// Waits for an overlapped operation up to `timeoutMs`; cancels it on timeout.
bool finish(HANDLE pipe, OVERLAPPED &ov, int timeoutMs, DWORD &transferred)
{
    if (WaitForSingleObject(ov.hEvent, DWORD(std::max(0, timeoutMs))) != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        GetOverlappedResult(pipe, &ov, &transferred, TRUE);
        return false;
    }
    return GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
}

// Reads one client's paths until it closes its end.
void readClient(HANDLE pipe, HANDLE event, std::wstring &text)
{
    const auto start = Clock::now();
    std::string bytes;
    char buffer[16384];
    while (millisecondsSince(start) < 2000) {
        OVERLAPPED ov{};
        ov.hEvent = event;
        ResetEvent(event);
        DWORD n = 0;
        if (!ReadFile(pipe, buffer, sizeof(buffer), nullptr, &ov) && GetLastError() != ERROR_IO_PENDING) break;
        if (!finish(pipe, ov, 2000 - millisecondsSince(start), n) || n == 0) break;
        bytes.append(buffer, n);
    }
    text.append(reinterpret_cast<const wchar_t *>(bytes.data()), bytes.size() / sizeof(wchar_t));
}
} // namespace

std::optional<std::vector<std::wstring>> collectInvocations(const std::wstring &verb, const std::vector<std::wstring> &paths)
{
    const Channel channel = channelFor(verb);
    if (sendToCollector(channel, paths)) return std::nullopt;

    HANDLE mutex = CreateMutexW(nullptr, FALSE, channel.mutex.c_str());
    const DWORD owned = mutex ? WaitForSingleObject(mutex, 0) : WAIT_FAILED;
    if (owned != WAIT_OBJECT_0 && owned != WAIT_ABANDONED) {
        // Another process is becoming the collector right now.
        if (mutex) CloseHandle(mutex);
        for (int i = 0; i < 30; ++i) {
            Sleep(100);
            if (sendToCollector(channel, paths)) return std::nullopt;
        }
        return paths; // give up and act alone
    }
    auto releaseMutex = [mutex] {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    };

    // Only this user, no remote clients.
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, FALSE};
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const std::wstring sddl = L"D:P(A;;GA;;;" + channel.sid + L")";
    if (!channel.sid.empty() && ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
        sa.lpSecurityDescriptor = descriptor;
    HANDLE pipe = CreateNamedPipeW(channel.pipe.c_str(), PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 0, 65536, 0,
                                   sa.lpSecurityDescriptor ? &sa : nullptr);
    if (descriptor) LocalFree(descriptor);
    if (pipe == INVALID_HANDLE_VALUE) {
        releaseMutex();
        return paths;
    }
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    std::vector<std::wstring> all = paths;
    const auto total = Clock::now();
    auto quiet = Clock::now();
    while (millisecondsSince(quiet) < kQuietMs && millisecondsSince(total) < kMaximumMs) {
        OVERLAPPED ov{};
        ov.hEvent = event;
        ResetEvent(event);
        bool connected = ConnectNamedPipe(pipe, &ov) != FALSE;
        if (!connected) {
            const DWORD error = GetLastError();
            // Connected before ConnectNamedPipe (NO_DATA: and already gone;
            // reading then just ends).
            if (error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA) {
                connected = true;
            } else if (error == ERROR_IO_PENDING) {
                DWORD n = 0;
                const int wait = std::min(kQuietMs - millisecondsSince(quiet), kMaximumMs - millisecondsSince(total));
                connected = finish(pipe, ov, wait, n);
            }
        }
        if (!connected) break;
        std::wstring text;
        readClient(pipe, event, text);
        DisconnectNamedPipe(pipe);
        std::size_t begin = 0;
        while (begin < text.size()) {
            std::size_t end = text.find(L'\n', begin);
            if (end == std::wstring::npos) end = text.size();
            if (end > begin) all.push_back(text.substr(begin, end - begin));
            begin = end + 1;
        }
        quiet = Clock::now();
    }
    CloseHandle(event);
    CloseHandle(pipe);
    releaseMutex();

    // Duplicates (case-insensitive, like Windows paths), first one kept.
    std::vector<std::wstring> unique;
    std::unordered_set<std::wstring> seen;
    for (const std::wstring &p : all) {
        std::wstring key = p;
        CharLowerBuffW(key.data(), DWORD(key.size()));
        if (seen.insert(key).second) unique.push_back(p);
    }
    return unique;
}
