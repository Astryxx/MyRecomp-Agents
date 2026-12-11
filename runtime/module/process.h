#pragma once
// Runs the compiler and the linker for the module build (process_win32.cpp, process_posix.cpp).
// The processes run at low priority and write their output to a file. They stop when the
// ToolRunner is destroyed and when the game exits.
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// UTF-8 text of a path, for an argument list
std::string PathArg(const std::filesystem::path& p);

class ToolRunner
{
public:
    ToolRunner();
    ~ToolRunner();
    ToolRunner(const ToolRunner&) = delete;
    ToolRunner& operator=(const ToolRunner&) = delete;

    // Starts exe with args (UTF-8, without the program name). Its output goes to log.
    // Returns false and sets error if the process does not start.
    bool Start(const std::filesystem::path& exe, const std::vector<std::string>& args, const std::filesystem::path& log,
               const std::string& name, std::string& error);

    struct Result
    {
        std::string name;
        std::filesystem::path log;
        int exitCode;
    };
    enum class Wait { Finished, Timeout, Failed };
    // Waits until one process ends, for at most timeoutMs
    Wait WaitAny(int timeoutMs, Result& result, std::string& error);

    size_t Running() const { return m_procs.size(); }
    void StopAll();

    // The number of compilers to run at the same time: one for each CPU thread that this
    // process can use, with at least 700 MB of free memory for each (the largest source files
    // need that much).
    static int JobCount();

private:
    struct Proc
    {
        intptr_t handle;   // Windows: process handle; POSIX: process ID
        std::string name;
        std::filesystem::path log;
    };
    std::vector<Proc> m_procs;
    void* m_job = nullptr;   // Windows: the job object that stops the processes with the game
};

// The arguments as a response file: one quoted argument on each line
std::string ResponseFile(const std::vector<std::string>& args);
