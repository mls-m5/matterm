#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Linux PTY/process ownership only. No terminal parsing, GUI, or input
// encoding. Prefer constructing before graphics/worker threads. Owns and reaps
// the child (unless adopted, see adopt()); do not waitpid it elsewhere. Destruction closes the PTY, sends
// HUP, then uses a bounded grace period before KILL/reaping if necessary.
class PtyProcess {
public:
    enum class ReadState { Data, WouldBlock, Closed };
    struct ReadResult {
        ReadState state;
        std::size_t count;
    };
    struct ExitStatus {
        int code = -1;
        int signal = 0;
    };

    enum class ColorCapability { Unspecified, TrueColor };

    // `workingDirectory`: the child starts there when it can chdir into it (empty or
    // unusable: the inherited directory).
    PtyProcess(const std::vector<std::string> &arguments,
               int columns,
               int rows,
               const std::string &term = "xterm-256color",
               ColorCapability color = ColorCapability::Unspecified,
               std::optional<std::vector<std::string>> environmentAllowList =
                   std::nullopt,
               const std::string &workingDirectory = {},
               // "NAME=value" entries added to the child's environment (after
               // the allow list).
               const std::vector<std::string> &extraEnvironment = {});
    ~PtyProcess();
    PtyProcess(const PtyProcess &) = delete;
    PtyProcess &operator=(const PtyProcess &) = delete;
    PtyProcess(PtyProcess &&) = delete;
    PtyProcess &operator=(PtyProcess &&) = delete;

    ReadResult read(char *buffer, std::size_t capacity);
    // Nonblocking: returns bytes accepted, possibly zero/partial. Caller queues
    // the remainder. CR/ETX etc. go to the tty driver, not simulated signals.
    std::size_t write(std::string_view bytes);
    void resize(int columns, int rows, int pixelWidth = 0, int pixelHeight = 0);
    // Nonblocking group signal; process ownership/reaping remains here.
    void signalProcessGroup(int signal) noexcept;
    // Observes exit without reaping, retaining the process-group identity for
    // callers that must finish group cleanup before releasing the leader.
    std::optional<ExitStatus> peekExit();
    std::optional<ExitStatus> pollExit();
    void terminate() noexcept;
    int nativeHandle() const noexcept;
    // The process the PTY started (0 once it was reaped), and the terminal's foreground
    // process group (0 if unknown): the shell's own, or the program the shell is running.
    // For asking /proc what a pane does (docs/TABS_PLAN.md section 9).
    int childPid() const noexcept;
    int foregroundProcessGroup() const noexcept;
    bool closed() const noexcept;

    // Handing a terminal over to another daemon (docs/tasks/daemon-handover.md).
    // A new pidfd of the program (close it when sent), -1 when there is none
    // (ended, or a kernel without pidfd_open).
    int openPidfd() const noexcept;
    // Lets go of the program without signalling it: the master is closed here,
    // the program keeps running (another process holds a copy of the master).
    // Nothing is signalled or reaped afterwards, also not by the destructor.
    void release() noexcept;
    // A program started by another process, handed over with its PTY master
    // and (when the kernel has one) a pidfd; both descriptors are taken over.
    // It is not our child: its end is seen on the pidfd or as EOF on the PTY,
    // and its exit status is unknown (-1, 0).
    static std::unique_ptr<PtyProcess> adopt(int master, int pid, int pidfd);

private:
    PtyProcess();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
