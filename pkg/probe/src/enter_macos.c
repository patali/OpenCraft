// The Enter key on standard input, read without a wait: the probe reads the device in the same loop.

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

static int32_t lines_waiting = 0;
static bool line_started = false;
static bool ended = false;

static void end_input(void) {
    ended = true;
    // The last line of a file or a pipe can have no line break.
    if (line_started) lines_waiting++;
    line_started = false;
}

static void read_waiting(void) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(STDIN_FILENO, &set);
    struct timeval now = {0, 0};
    // `select`, because `poll` of macOS does not support each type of device file.
    int ready = select(STDIN_FILENO + 1, &set, NULL, NULL, &now);
    if (ready < 0 && errno != EINTR) end_input();
    if (ready <= 0) return;
    char buf[256];
    ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    if (n < 0 && errno == EINTR) return;
    if (n <= 0) {
        end_input();
        return;
    }
    for (ssize_t i = 0; i < n; i++) {
        if (buf[i] == '\n') lines_waiting++;
        line_started = buf[i] != '\n';
    }
}

void oc_probe_enter_discard_typed(void) {
    tcflush(STDIN_FILENO, TCIFLUSH);
}

// 1: one line ended. 0: no line waits. -1: standard input is closed, thus no line can come.
int32_t oc_probe_enter_take(void) {
    if (lines_waiting == 0 && !ended) read_waiting();
    if (lines_waiting > 0) {
        lines_waiting--;
        return 1;
    }
    return ended ? -1 : 0;
}
