// process.h for Linux
#include "process.h"

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <format>
#include <fstream>
#include <thread>

#include <fcntl.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace fs = std::filesystem;

std::string PathArg(const fs::path& p) { return p.string(); }

std::string ResponseFile(const std::vector<std::string>& args)
{
    // GNU quoting, the default of ld.lld on this platform
    std::string text;
    for (const std::string& a : args)
    {
        text += '"';
        for (char c : a)
        {
            if (c == '"' || c == '\\') text += '\\';
            text += c;
        }
        text += "\"\n";
    }
    return text;
}

ToolRunner::ToolRunner() = default;
ToolRunner::~ToolRunner() { StopAll(); }

bool ToolRunner::Start(const fs::path& exe, const std::vector<std::string>& args, const fs::path& log, const std::string& name,
                       std::string& error)
{
    const std::string exePath = exe.string();
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(exePath.c_str()));
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    int out = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    // The child writes errno to this pipe if exec fails. A successful exec closes it.
    int status[2] = { -1, -1 };
    if (out < 0 || pipe2(status, O_CLOEXEC) != 0)
    {
        error = std::format("cannot write {}: {}", log.string(), strerror(errno));
        if (out >= 0) close(out);
        return false;
    }
    const pid_t parent = getpid();
    const pid_t pid = fork();
    if (pid == 0)
    {
        // Only async-signal-safe calls from here: other threads can hold locks at the fork.
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent) _exit(127);
        setpriority(PRIO_PROCESS, 0, 10);
        dup2(out, STDOUT_FILENO);
        dup2(out, STDERR_FILENO);
        execv(exePath.c_str(), argv.data());
        int e = errno;
        (void)!write(status[1], &e, sizeof e);
        _exit(127);
    }
    int e = pid < 0 ? errno : 0;
    close(out);
    close(status[1]);
    if (pid > 0)
    {
        ssize_t n;
        do n = read(status[0], &e, sizeof e);
        while (n < 0 && errno == EINTR);
        if (n != (ssize_t)sizeof e) e = 0;
        else waitpid(pid, nullptr, 0);
    }
    close(status[0]);
    if (e != 0)
    {
        error = std::format("{}: {}", exePath, strerror(e));
        return false;
    }
    m_procs.push_back({ (intptr_t)pid, name, log });
    return true;
}

ToolRunner::Wait ToolRunner::WaitAny(int timeoutMs, Result& result, std::string& error)
{
    constexpr int kStepMs = 10;
    for (int waited = 0;; waited += kStepMs)
    {
        for (size_t i = 0; i < m_procs.size(); i++)
        {
            int st = 0;
            pid_t r = waitpid((pid_t)m_procs[i].handle, &st, WNOHANG);
            if (r == 0 || (r < 0 && errno == EINTR)) continue;
            if (r < 0)
            {
                error = strerror(errno);
                return Wait::Failed;
            }
            // a signal is reported as the shell does: 128 + its number
            result = { m_procs[i].name, m_procs[i].log, WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st) };
            m_procs.erase(m_procs.begin() + (ptrdiff_t)i);
            return Wait::Finished;
        }
        if (waited >= timeoutMs) return Wait::Timeout;
        timespec ts{ 0, kStepMs * 1000000 };
        nanosleep(&ts, nullptr);
    }
}

void ToolRunner::StopAll()
{
    for (const Proc& p : m_procs) kill((pid_t)p.handle, SIGKILL);
    for (const Proc& p : m_procs) waitpid((pid_t)p.handle, nullptr, 0);
    m_procs.clear();
}

int ToolRunner::JobCount()
{
    int n = (int)std::max(1u, std::thread::hardware_concurrency());
    cpu_set_t set;
    if (sched_getaffinity(0, sizeof set, &set) == 0) n = std::min(n, std::max(1, CPU_COUNT(&set)));
    std::ifstream f("/proc/meminfo");
    std::string key, unit;
    for (uint64_t kb = 0; f >> key >> kb; std::getline(f, unit))
        if (key == "MemAvailable:")
        {
            n = std::min<int>(n, (int)std::max<uint64_t>(1, kb / (700ull << 10)));
            break;
        }
    return std::clamp(n, 1, 64);
}
