// process.h for Windows
#include "process.h"

#include <algorithm>
#include <bit>
#include <format>
#include <thread>

#include <windows.h>

namespace fs = std::filesystem;

namespace
{
// Quotes one argument by the rules of CommandLineToArgvW
std::wstring Quote(const std::wstring& s)
{
    if (!s.empty() && s.find_first_of(L" \t\"") == std::wstring::npos) return s;
    std::wstring r = L"\"";
    for (size_t i = 0; i < s.size(); i++)
    {
        size_t bs = 0;
        while (i < s.size() && s[i] == L'\\') { bs++; i++; }
        if (i == s.size()) { r.append(bs * 2, L'\\'); break; }
        if (s[i] == L'"') r.append(bs * 2 + 1, L'\\');
        else r.append(bs, L'\\');
        r += s[i];
    }
    return r + L"\"";
}

std::wstring Widen(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())).wstring(); }
}   // namespace

std::string PathArg(const fs::path& p)
{
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

std::string ResponseFile(const std::vector<std::string>& args)
{
    std::string text;
    for (const std::string& a : args)
    {
        std::u8string q = fs::path(Quote(Widen(a))).u8string();
        text.append(q.begin(), q.end());
        text += '\n';
    }
    return text;
}

ToolRunner::ToolRunner()
{
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    m_job = job;
}

ToolRunner::~ToolRunner()
{
    StopAll();
    if (m_job) CloseHandle((HANDLE)m_job);
}

bool ToolRunner::Start(const fs::path& exe, const std::vector<std::string>& args, const fs::path& log, const std::string& name,
                       std::string& error)
{
    std::wstring cmd = Quote(exe.wstring());
    for (const std::string& a : args) cmd += L" " + Quote(Widen(a));
    SECURITY_ATTRIBUTES sa{ sizeof sa, nullptr, TRUE };
    HANDLE out = CreateFileW(log.wstring().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE)
    {
        error = std::format("cannot write {}, error {}", log.string(), GetLastError());
        return false;
    }
    STARTUPINFOW si{ sizeof si };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = out;
    si.hStdError = out;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
    DWORD err = GetLastError();
    CloseHandle(out);
    if (!ok)
    {
        error = std::format("{}, error {}", exe.string(), err);
        return false;
    }
    AssignProcessToJobObject((HANDLE)m_job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    m_procs.push_back({ (intptr_t)pi.hProcess, name, log });
    return true;
}

ToolRunner::Wait ToolRunner::WaitAny(int timeoutMs, Result& result, std::string& error)
{
    std::vector<HANDLE> hs;
    for (const Proc& p : m_procs) hs.push_back((HANDLE)p.handle);
    DWORD w = WaitForMultipleObjects((DWORD)hs.size(), hs.data(), FALSE, (DWORD)timeoutMs);
    if (w == WAIT_TIMEOUT) return Wait::Timeout;
    if (w >= WAIT_OBJECT_0 + hs.size())
    {
        error = std::format("error {}", GetLastError());
        return Wait::Failed;
    }
    Proc p = m_procs[w - WAIT_OBJECT_0];
    m_procs.erase(m_procs.begin() + (w - WAIT_OBJECT_0));
    DWORD code = 1;
    GetExitCodeProcess((HANDLE)p.handle, &code);
    CloseHandle((HANDLE)p.handle);
    result = { p.name, p.log, (int)code };
    return Wait::Finished;
}

void ToolRunner::StopAll()
{
    for (const Proc& p : m_procs)
    {
        TerminateProcess((HANDLE)p.handle, 1);
        CloseHandle((HANDLE)p.handle);
    }
    m_procs.clear();
}

int ToolRunner::JobCount()
{
    int n = (int)std::max(1u, std::thread::hardware_concurrency());
    DWORD_PTR mask = 0, sys = 0;
    if (GetProcessAffinityMask(GetCurrentProcess(), &mask, &sys) && mask) n = std::min(n, (int)std::popcount((uint64_t)mask));
    MEMORYSTATUSEX ms{ sizeof ms };
    if (GlobalMemoryStatusEx(&ms)) n = std::min<int>(n, (int)std::max<uint64_t>(1, ms.ullAvailPhys / (700ull << 20)));
    return std::clamp(n, 1, MAXIMUM_WAIT_OBJECTS);
}
