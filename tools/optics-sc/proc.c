/*
 * tools/optics-sc/proc.c — the subprocess seam (ADR-0197).
 */

#include "proc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Keep the LAST `tail_size - 1` bytes of child output: a compiler's actionable
 * line is at the end, and a build system that echoes our message should not
 * carry a megabyte of context. */
static size_t bounded_strlen(const char *text, size_t limit) {
    size_t length = 0;
    while (length < limit && text[length])
        length++;
    return length;
}

static void tail_append(char *tail, size_t tail_size, const char *chunk, size_t length) {
    if (tail_size == 0)
        return;
    size_t capacity = tail_size - 1;
    size_t kept = bounded_strlen(tail, capacity);
    if (length >= capacity) {
        memcpy(tail, chunk + (length - capacity), capacity);
        tail[capacity] = '\0';
        return;
    }
    size_t overflow = kept + length > capacity ? kept + length - capacity : 0;
    if (overflow) {
        memmove(tail, tail + overflow, kept - overflow);
        kept -= overflow;
    }
    memcpy(tail + kept, chunk, length);
    tail[kept + length] = '\0';
}

static void set_error(char *error, size_t error_size, const char *message) {
    if (error && error_size)
        (void)snprintf(error, error_size, "%s", message);
}

#ifdef _WIN32

#include <windows.h>

/* Windows builds a command line as one string, so every argument that contains a
 * space or a quote has to be escaped by the C runtime's rules. */
static void append_quoted(char **cursor, const char *arg, char *limit) {
    char *out = *cursor;
    bool needs_quotes = false;
    for (const char *c = arg; *c; ++c) {
        if (*c == ' ' || *c == '\t' || *c == '"') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) {
        while (*arg && out + 1 < limit)
            *out++ = *arg++;
        *cursor = out;
        return;
    }
    if (out + 1 < limit)
        *out++ = '"';
    size_t backslashes = 0;
    for (const char *c = arg; *c; ++c) {
        if (*c == '\\') {
            backslashes++;
            continue;
        }
        if (*c == '"') {
            for (size_t i = 0; i < backslashes * 2 + 1 && out + 1 < limit; ++i)
                *out++ = '\\';
            if (out + 1 < limit)
                *out++ = '"';
            backslashes = 0;
            continue;
        }
        for (size_t i = 0; i < backslashes && out + 1 < limit; ++i)
            *out++ = '\\';
        backslashes = 0;
        if (out + 1 < limit)
            *out++ = *c;
    }
    for (size_t i = 0; i < backslashes * 2 && out + 1 < limit; ++i)
        *out++ = '\\';
    if (out + 1 < limit)
        *out++ = '"';
    *cursor = out;
}

int optics_sc_proc_run(char *const argv[], char *out_tail, size_t tail_size, char *error,
                       size_t error_size) {
    if (out_tail && tail_size)
        out_tail[0] = '\0';

    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa, .bInheritHandle = TRUE};
    HANDLE read_end = nullptr;
    HANDLE write_end = nullptr;
    if (!CreatePipe(&read_end, &write_end, &sa, 0)) {
        set_error(error, error_size, "CreatePipe failed");
        return -1;
    }
    SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

    size_t length = 0;
    for (char *const *a = argv; *a; ++a)
        length += strlen(*a) + 4;
    char *command = calloc(length + 1, 1);
    if (!command) {
        set_error(error, error_size, "out of memory");
        CloseHandle(read_end);
        CloseHandle(write_end);
        return -1;
    }
    char *cursor = command;
    char *limit = command + length - 1;
    for (char *const *a = argv; *a; ++a) {
        if (cursor != command && cursor + 1 < limit)
            *cursor++ = ' ';
        append_quoted(&cursor, *a, limit);
    }
    *cursor = '\0';

    STARTUPINFOA si = {.cb = sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = write_end;
    si.hStdError = write_end;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi = {};
    BOOL started = CreateProcessA(nullptr, command, nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                  nullptr, nullptr, &si, &pi);
    free(command);
    CloseHandle(write_end);
    if (!started) {
        set_error(error, error_size, "could not start the program (CreateProcess failed)");
        CloseHandle(read_end);
        return -1;
    }

    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(read_end, chunk, sizeof chunk, &got, nullptr) && got > 0)
        tail_append(out_tail, tail_size, chunk, got);
    CloseHandle(read_end);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD status = 1;
    GetExitCodeProcess(pi.hProcess, &status);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)status;
}

#else

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

int optics_sc_proc_run(char *const argv[], char *out_tail, size_t tail_size, char *error,
                       size_t error_size) {
    if (out_tail && tail_size)
        out_tail[0] = '\0';

    int fds[2];
    if (pipe(fds) != 0) {
        set_error(error, error_size, strerror(errno));
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        set_error(error, error_size, strerror(errno));
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0 || dup2(fds[1], STDERR_FILENO) < 0)
            _exit(127);
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }

    close(fds[1]);
    char chunk[4096];
    for (;;) {
        ssize_t got = read(fds[0], chunk, sizeof chunk);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (got == 0)
            break;
        tail_append(out_tail, tail_size, chunk, (size_t)got);
    }
    close(fds[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            set_error(error, error_size, strerror(errno));
            return -1;
        }
    }
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) {
        char buffer[96];
        (void)snprintf(buffer, sizeof buffer, "terminated by signal %d", WTERMSIG(status));
        set_error(error, error_size, buffer);
        return -1;
    }
    return -1;
}

#endif
