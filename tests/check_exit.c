// Shell statuses merge signals with valid exit codes in the range 128..255.
// Inspect waitpid's status before that information is lost.
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int expected_exit(const char *text) {
    if (strncmp(text, "signal:", 7) == 0) {
        const char *name = text + 7;
        if (strcmp(name, "SIGILL") == 0) return 256 + SIGILL;
        if (strcmp(name, "SIGFPE") == 0) return 256 + SIGFPE;
        if (strcmp(name, "SIGSEGV") == 0) return 256 + SIGSEGV;
        fprintf(stderr, "check_exit: unsupported signal expectation\n");
        return -1;
    }
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || end == text || *end || value < 0 || value > 255) {
        fprintf(stderr, "check_exit: expected code must be 0..255\n");
        return -1;
    }
    return (int)value;
}

static void execute_child(const char *path, int channel[2]) {
    close(channel[0]);
    // A deliberate trap test must not leave a core file in the working tree.
    struct rlimit core_limit = {0, 0};
    if (setrlimit(RLIMIT_CORE, &core_limit) == 0) execl(path, path, (char *)NULL);
    int error = errno;
    ssize_t written;
    do {
        written = write(channel[1], &error, sizeof(error));
    } while (written < 0 && errno == EINTR);
    _exit(127);
}

static int child_status(pid_t child) {
    struct timespec started;
    if (clock_gettime(CLOCK_MONOTONIC, &started) < 0) {
        kill(child, SIGKILL);
        waitpid(child, NULL, 0);
        fprintf(stderr, "check_exit: cannot start execution timer\n");
        return -1;
    }
    int status;
    for (;;) {
        pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) return status;
        if (result < 0 && errno == EINTR) continue;
        if (result < 0) {
            fprintf(stderr, "check_exit: waitpid: %s\n", strerror(errno));
            return -1;
        }
        struct timespec now;
        int timed_out = clock_gettime(CLOCK_MONOTONIC, &now) < 0;
        if (!timed_out) {
            time_t elapsed = now.tv_sec - started.tv_sec;
            timed_out = elapsed > 5 || (elapsed == 5 && now.tv_nsec >= started.tv_nsec);
        }
        if (timed_out) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            fprintf(stderr, "check_exit: execution timed out (5 seconds)\n");
            return -1;
        }
        struct timespec pause = {0, 10000000};
        nanosleep(&pause, NULL);
    }
}

static int check_status(int status, int expected) {
    if (expected >= 256) {
        if (WIFSIGNALED(status) && WTERMSIG(status) == expected - 256) return 0;
        if (WIFEXITED(status))
            fprintf(stderr, "expected signal %d, got exit %d\n", expected - 256, WEXITSTATUS(status));
        else if (WIFSIGNALED(status))
            fprintf(stderr, "expected signal %d, got signal %d\n", expected - 256, WTERMSIG(status));
        else fprintf(stderr, "check_exit: unexpected child status\n");
        return 1;
    }
    if (WIFEXITED(status)) {
        int actual = WEXITSTATUS(status);
        if (actual == expected) return 0;
        fprintf(stderr, "expected exit %d, got exit %d\n", expected, actual);
    } else if (WIFSIGNALED(status)) {
        fprintf(stderr, "expected exit %d, got signal %d\n",
                expected, WTERMSIG(status));
    } else {
        fprintf(stderr, "check_exit: unexpected child status\n");
    }
    return 1;
}

static int run_program(const char *path, int expected) {
    int channel[2];
    if (pipe(channel) < 0) {
        fprintf(stderr, "check_exit: pipe: %s\n", strerror(errno));
        return 1;
    }
    // EOF on this pipe means exec succeeded; otherwise it carries errno.
    if (fcntl(channel[1], F_SETFD, FD_CLOEXEC) < 0) {
        fprintf(stderr, "check_exit: fcntl: %s\n", strerror(errno));
        close(channel[0]);
        close(channel[1]);
        return 1;
    }
    pid_t child = fork();
    if (child == 0) execute_child(path, channel);
    if (child < 0) {
        fprintf(stderr, "check_exit: fork: %s\n", strerror(errno));
        close(channel[0]);
        close(channel[1]);
        return 1;
    }
    close(channel[1]);
    int error = 0;
    ssize_t received;
    do {
        received = read(channel[0], &error, sizeof(error));
    } while (received < 0 && errno == EINTR);
    close(channel[0]);
    int status = child_status(child);
    if (received != 0) {
        if (received == (ssize_t)sizeof(error)) {
            fprintf(stderr, "check_exit: cannot execute %s: %s\n",
                    path, strerror(error));
        } else {
            fprintf(stderr, "check_exit: could not read execution status\n");
        }
        return 1;
    }
    return status < 0 ? 1 : check_status(status, expected);
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: check_exit <expected code|signal:NAME> <program>\n");
        return 1;
    }
    int expected = expected_exit(argv[1]);
    return expected < 0 ? 1 : run_program(argv[2], expected);
}
