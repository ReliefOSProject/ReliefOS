#include "process.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern "C" char **environ;

namespace relief {
namespace {

constexpr size_t OutputLimit = 64u * 1024u * 1024u;
constexpr size_t ErrorLimit = 1024u * 1024u;
constexpr size_t MaxArguments = 8192;
constexpr unsigned ReadChunk = 4096;
constexpr uint64_t DrainGraceMs = 200;
constexpr uint64_t KillGraceMs = 200;
constexpr uint64_t PostKillDrainMs = 75;
char ChildLocaleAll[] = "LC_ALL=C";
char ChildLang[] = "LANG=C";

struct State {
    pid_t pid;
    pid_t process_group;
    int output_fd;
    int errors_fd;
    int exec_fd;
    int exit_status;
    int exec_errno;
    int active;
    int reaped;
    int cancelable;
    int term_sent;
    int kill_sent;
    int truncated;
    int read_turn;
    uint64_t leader_exit_ms;
    uint64_t term_sent_ms;
    uint64_t kill_sent_ms;
    char *output_data;
    size_t output_length;
    size_t output_capacity;
    char *errors_data;
    size_t errors_length;
    size_t errors_capacity;
    char exec_error_bytes[sizeof(int)];
    size_t exec_error_length;
};

void initialize_state(State *state)
{
    memset(state, 0, sizeof(*state));
    state->pid = -1;
    state->process_group = -1;
    state->output_fd = -1;
    state->errors_fd = -1;
    state->exec_fd = -1;
    state->exit_status = -1;
    state->read_turn = 0;
}

void close_fd(int &fd)
{
    if (fd >= 0) {
        (void)close(fd);
        fd = -1;
    }
}

void close_streams(State *state)
{
    close_fd(state->output_fd);
    close_fd(state->errors_fd);
    close_fd(state->exec_fd);
}

void release_state(State *state)
{
    if (!state) return;
    close_streams(state);
    free(state->output_data);
    free(state->errors_data);
    free(state);
}

uint64_t monotonic_ms()
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) < 0) return 0;
    return static_cast<uint64_t>(now.tv_sec) * 1000u +
        static_cast<uint64_t>(now.tv_nsec / 1000000u);
}

bool set_descriptor_flags(int fd, int command, int flag)
{
    int value = fcntl(fd, command == F_SETFD ? F_GETFD : F_GETFL);
    if (value < 0) return false;
    return fcntl(fd, command, value | flag) == 0;
}

bool make_pipe(int descriptors[2])
{
    if (pipe(descriptors) < 0) return false;
    if (!set_descriptor_flags(descriptors[0], F_SETFD, FD_CLOEXEC) ||
        !set_descriptor_flags(descriptors[1], F_SETFD, FD_CLOEXEC)) {
        int saved = errno;
        close(descriptors[0]);
        close(descriptors[1]);
        descriptors[0] = descriptors[1] = -1;
        errno = saved;
        return false;
    }
    return true;
}

bool set_nonblocking(int fd)
{
    return set_descriptor_flags(fd, F_SETFL, O_NONBLOCK);
}

bool is_locale_environment_entry(const char *entry)
{
    return strncmp(entry, "LC_ALL=", 7) == 0 || strncmp(entry, "LANG=", 5) == 0;
}

char **make_child_environment()
{
    size_t count = 0;
    size_t max_entries = static_cast<size_t>(-1) / sizeof(char *) - 3;
    if (environ) {
        while (environ[count]) {
            if (count == max_entries) {
                errno = E2BIG;
                return nullptr;
            }
            ++count;
        }
    }

    size_t retained = 0;
    for (size_t i = 0; i < count; ++i)
        if (!is_locale_environment_entry(environ[i])) ++retained;
    if (retained > static_cast<size_t>(-1) / sizeof(char *) - 3) {
        errno = E2BIG;
        return nullptr;
    }

    char **child_environment = static_cast<char **>(
        malloc((retained + 3) * sizeof(char *)));
    if (!child_environment) return nullptr;

    size_t at = 0;
    for (size_t i = 0; i < count; ++i)
        if (!is_locale_environment_entry(environ[i])) child_environment[at++] = environ[i];
    child_environment[at++] = ChildLocaleAll;
    child_environment[at++] = ChildLang;
    child_environment[at] = nullptr;
    return child_environment;
}

void setup_failure(State *state, int error)
{
    close_streams(state);
    state->exec_errno = error;
    state->exit_status = 127;
    state->active = 0;
}

bool append_bytes(State *state, char *&buffer, size_t &length, size_t &capacity,
    size_t limit, const char *bytes, size_t count)
{
    if (!count) return true;
    size_t available = length < limit ? limit - length : 0;
    size_t take = count < available ? count : available;
    if (take < count) state->truncated = 1;
    if (!take) return true;

    size_t required = length + take + 1;
    if (capacity < required) {
        size_t grown = capacity ? capacity : 4096;
        while (grown < required) {
            size_t next = grown <= limit / 2 ? grown * 2 : limit + 1;
            if (next <= grown) { grown = required; break; }
            grown = next;
        }
        if (grown > limit + 1) grown = limit + 1;
        char *replacement = static_cast<char *>(realloc(buffer, grown));
        if (!replacement) {
            state->truncated = 1;
            return false;
        }
        buffer = replacement;
        capacity = grown;
    }
    memcpy(buffer + length, bytes, take);
    length += take;
    buffer[length] = '\0';
    return true;
}

void append_error(State *state, const char *bytes, size_t count)
{
    append_bytes(state, state->errors_data, state->errors_length,
        state->errors_capacity, ErrorLimit, bytes, count);
}

void terminate_group(State *state, int signal_number)
{
    if (state->process_group > 0) (void)kill(-state->process_group, signal_number);
}

void request_termination(State *state)
{
    if (!state->term_sent) {
        terminate_group(state, SIGTERM);
        state->term_sent = 1;
        state->term_sent_ms = monotonic_ms();
    }
}

void reset_child_signals()
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, nullptr);
    sigaction(SIGQUIT, &action, nullptr);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGHUP, &action, nullptr);
    sigaction(SIGPIPE, &action, nullptr);
}

void child_failure(int fd, int error)
{
    const char *bytes = reinterpret_cast<const char *>(&error);
    size_t left = sizeof(error);
    while (left) {
        ssize_t wrote = write(fd, bytes, left);
        if (wrote > 0) {
            bytes += wrote;
            left -= static_cast<size_t>(wrote);
        } else if (wrote < 0 && errno == EINTR) continue;
        else break;
    }
    _exit(127);
}

size_t argument_count(const char *const argv[])
{
    if (!argv || !argv[0]) return 0;
    size_t count = 0;
    while (count < MaxArguments && argv[count]) ++count;
    if (count == MaxArguments) return 0;
    return count;
}

void fail_start(State *state, int error)
{
    setup_failure(state, error ? error : EIO);
}

void child_exec(const char *const argv[], int out_pipe[2], int err_pipe[2],
    int exec_pipe[2], char *const child_environment[])
{
    close(out_pipe[0]);
    close(err_pipe[0]);
    close(exec_pipe[0]);
    int null_fd = open("/dev/null", O_RDONLY);
    if (null_fd < 0) child_failure(exec_pipe[1], errno);
    if (dup2(null_fd, STDIN_FILENO) < 0) child_failure(exec_pipe[1], errno);
    if (null_fd != STDIN_FILENO) close(null_fd);
    if (dup2(out_pipe[1], STDOUT_FILENO) < 0) child_failure(exec_pipe[1], errno);
    if (dup2(err_pipe[1], STDERR_FILENO) < 0) child_failure(exec_pipe[1], errno);
    close(out_pipe[1]);
    close(err_pipe[1]);
    reset_child_signals();
    if (setpgid(0, 0) < 0 && errno != EACCES) child_failure(exec_pipe[1], errno);
    execve(argv[0], const_cast<char *const *>(argv), child_environment);
    child_failure(exec_pipe[1], errno);
}

void record_wait_status(State *state, int status)
{
    if (WIFEXITED(status)) state->exit_status = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) state->exit_status = 128 + WTERMSIG(status);
    else state->exit_status = 127;
    state->reaped = 1;
    state->leader_exit_ms = monotonic_ms();
}

void poll_child(State *state)
{
    if (state->reaped || state->pid <= 0) return;
    int status = 0;
    pid_t result;
    do { result = waitpid(state->pid, &status, WNOHANG); }
    while (result < 0 && errno == EINTR);
    if (result == state->pid) record_wait_status(state, status);
    else if (result < 0 && errno == ECHILD) {
        state->exec_errno = state->exec_errno ? state->exec_errno : ECHILD;
        state->exit_status = 127;
        state->reaped = 1;
        state->leader_exit_ms = monotonic_ms();
    }
}

void read_exec_status(State *state, unsigned &budget)
{
    if (state->exec_fd < 0 || !budget) return;
    size_t left = sizeof(int) - state->exec_error_length;
    size_t take = left < budget ? left : budget;
    ssize_t result;
    do { result = read(state->exec_fd, state->exec_error_bytes + state->exec_error_length, take); }
    while (result < 0 && errno == EINTR);
    if (result > 0) {
        state->exec_error_length += static_cast<size_t>(result);
        budget -= static_cast<unsigned>(result);
        if (state->exec_error_length == sizeof(int)) {
            memcpy(&state->exec_errno, state->exec_error_bytes, sizeof(int));
            close_fd(state->exec_fd);
        }
    } else if (result == 0) {
        if (state->exec_error_length && !state->exec_errno) state->exec_errno = EIO;
        close_fd(state->exec_fd);
    }
    else if (errno != EAGAIN && errno != EWOULDBLOCK) {
        state->exec_errno = errno;
        close_fd(state->exec_fd);
    }
}

void close_finished_stream(State *state, int slot)
{
    if (slot == 0) close_fd(state->output_fd);
    else close_fd(state->errors_fd);
}

int stream_fd(const State *state, int slot)
{
    return slot == 0 ? state->output_fd : state->errors_fd;
}

void read_one_stream(State *state, int slot, unsigned &budget, bool &progressed,
    bool &blocked)
{
    int fd = stream_fd(state, slot);
    if (fd < 0 || !budget || blocked) return;
    char bytes[ReadChunk];
    size_t take = budget < sizeof(bytes) ? budget : sizeof(bytes);
    ssize_t result;
    do { result = read(fd, bytes, take); } while (result < 0 && errno == EINTR);
    if (result > 0) {
        size_t count = static_cast<size_t>(result);
        budget -= static_cast<unsigned>(count);
        progressed = true;
        if (slot == 0)
            append_bytes(state, state->output_data, state->output_length,
                state->output_capacity, OutputLimit, bytes, count);
        else append_error(state, bytes, count);
    } else if (result == 0) close_finished_stream(state, slot);
    else if (errno == EAGAIN || errno == EWOULDBLOCK) blocked = true;
    else close_finished_stream(state, slot);
}

bool streams_closed(const State *state)
{
    return state->output_fd < 0 && state->errors_fd < 0 && state->exec_fd < 0;
}

bool process_group_exists(const State *state)
{
    if (state->process_group <= 0) return false;
    if (kill(-state->process_group, 0) == 0) return true;
    return errno == EPERM;
}

void maintenance(State *state)
{
    uint64_t now = monotonic_ms();
    if (state->reaped && !state->term_sent &&
        (!streams_closed(state) || process_group_exists(state)) &&
        now >= state->leader_exit_ms && now - state->leader_exit_ms >= DrainGraceMs)
        request_termination(state);
    if (state->term_sent && !state->kill_sent && now >= state->term_sent_ms &&
        now - state->term_sent_ms >= KillGraceMs) {
        if (process_group_exists(state)) terminate_group(state, SIGKILL);
        state->kill_sent = 1;
        state->kill_sent_ms = now;
    }
    if (state->kill_sent && now >= state->kill_sent_ms &&
        now - state->kill_sent_ms >= PostKillDrainMs && !streams_closed(state)) {
        close_fd(state->output_fd);
        close_fd(state->errors_fd);
        close_fd(state->exec_fd);
    }
    bool process_cleanup_done = !state->term_sent && !process_group_exists(state);
    if (state->term_sent && state->kill_sent && now >= state->kill_sent_ms &&
        now - state->kill_sent_ms >= PostKillDrainMs) process_cleanup_done = true;
    if (state->reaped && streams_closed(state) && process_cleanup_done) {
        state->active = 0;
        state->pid = -1;
        state->process_group = -1;
    }
}

} // namespace

Process::Process() : state_(calloc(1, sizeof(State)))
{
    if (state_) initialize_state(static_cast<State *>(state_));
}

Process::~Process()
{
    State *state = static_cast<State *>(state_);
    if (!state) return;
    if (state->active && state->pid > 0) {
        terminate_group(state, SIGTERM);
        struct timespec grace = {0, 100000000L};
        while (nanosleep(&grace, &grace) < 0 && errno == EINTR) {}
        terminate_group(state, SIGKILL);
        close_streams(state);
        int status = 0;
        pid_t result;
        do { result = waitpid(state->pid, &status, 0); }
        while (result < 0 && errno == EINTR);
    }
    release_state(state);
    state_ = nullptr;
}

bool Process::start(const char *const argv[], bool cancelable)
{
    State *state = static_cast<State *>(state_);
    if (!state || state->active) return false;

    close_streams(state);
    free(state->output_data);
    free(state->errors_data);
    initialize_state(state);
    if (!argument_count(argv)) {
        fail_start(state, EINVAL);
        return false;
    }
    state->cancelable = cancelable ? 1 : 0;
    char **child_environment = make_child_environment();
    if (!child_environment) {
        fail_start(state, errno ? errno : ENOMEM);
        return false;
    }

    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    int exec_pipe[2] = {-1, -1};
    int error = 0;
    if (!make_pipe(out_pipe) || !make_pipe(err_pipe) || !make_pipe(exec_pipe)) error = errno;
    if (!error && (!set_nonblocking(out_pipe[0]) || !set_nonblocking(err_pipe[0]) ||
        !set_nonblocking(exec_pipe[0]))) error = errno;

    pid_t child = -1;
    if (!error) {
        child = fork();
        if (child < 0) error = errno;
    }
    if (error) {
        for (int i = 0; i < 2; ++i) {
            if (out_pipe[i] >= 0) close(out_pipe[i]);
            if (err_pipe[i] >= 0) close(err_pipe[i]);
            if (exec_pipe[i] >= 0) close(exec_pipe[i]);
        }
        free(child_environment);
        fail_start(state, error);
        return false;
    }
    if (child == 0) child_exec(argv, out_pipe, err_pipe, exec_pipe, child_environment);

    state->pid = child;
    state->process_group = child;
    state->active = 1;
    state->output_fd = out_pipe[0];
    state->errors_fd = err_pipe[0];
    state->exec_fd = exec_pipe[0];
    close(out_pipe[1]);
    close(err_pipe[1]);
    close(exec_pipe[1]);
    (void)setpgid(child, child);
    free(child_environment);
    return true;
}

bool Process::step(unsigned budget)
{
    State *state = static_cast<State *>(state_);
    if (!state || !state->active) return false;

    unsigned remaining = budget;
    read_exec_status(state, remaining);

    int blocked[2] = {0, 0};
    bool any_progress = true;
    while (remaining && any_progress) {
        any_progress = false;
        int first_slot = state->read_turn;
        for (int offset = 0; offset < 2 && remaining; ++offset) {
            int slot = (first_slot + offset) % 2;
            bool progressed = false;
            bool is_blocked = blocked[slot] != 0;
            read_one_stream(state, slot, remaining, progressed, is_blocked);
            if (is_blocked) blocked[slot] = 1;
            if (progressed) {
                any_progress = true;
                state->read_turn = (slot + 1) % 2;
            }
        }
    }

    poll_child(state);
    maintenance(state);
    return state->active != 0;
}

bool Process::running() const
{
    const State *state = static_cast<const State *>(state_);
    return state && state->active;
}

int Process::exit_code() const
{
    const State *state = static_cast<const State *>(state_);
    return state ? state->exit_status : -1;
}

int Process::exec_error() const
{
    const State *state = static_cast<const State *>(state_);
    return state ? state->exec_errno : ENOMEM;
}

const char *Process::output() const
{
    const State *state = static_cast<const State *>(state_);
    return state && state->output_data ? state->output_data : "";
}

size_t Process::output_size() const
{
    const State *state = static_cast<const State *>(state_);
    return state ? state->output_length : 0;
}

const char *Process::errors() const
{
    const State *state = static_cast<const State *>(state_);
    return state && state->errors_data ? state->errors_data : "";
}

size_t Process::errors_size() const
{
    const State *state = static_cast<const State *>(state_);
    return state ? state->errors_length : 0;
}

void Process::consume_output(size_t count)
{
    State *state = static_cast<State *>(state_);
    if (!state || !count) return;
    if (count > state->output_length) count = state->output_length;
    state->output_length -= count;
    if (state->output_data) {
        memmove(state->output_data, state->output_data + count, state->output_length);
        state->output_data[state->output_length] = 0;
    }
}

void Process::consume_errors(size_t count)
{
    State *state = static_cast<State *>(state_);
    if (!state || !count) return;
    if (count > state->errors_length) count = state->errors_length;
    state->errors_length -= count;
    if (state->errors_data) {
        memmove(state->errors_data, state->errors_data + count, state->errors_length);
        state->errors_data[state->errors_length] = 0;
    }
}

bool Process::truncated() const
{
    const State *state = static_cast<const State *>(state_);
    return state && state->truncated;
}

bool Process::cancel()
{
    State *state = static_cast<State *>(state_);
    if (!state || !state->active || !state->cancelable) return false;
    request_termination(state);
    return true;
}

bool Process::request_stop()
{
    State *state = static_cast<State *>(state_);
    if (!state || !state->active || state->reaped || state->pid <= 0 || !state->cancelable) return false;
    return kill(state->pid, SIGTERM) == 0;
}

} // namespace relief
