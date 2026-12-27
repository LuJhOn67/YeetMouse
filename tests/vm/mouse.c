// Runs as init's child in the VM: fake mouse -> yeetmouse.ko -> evdev, then check what comes out
#include <dirent.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static int ui, ev, failed;

static void param(const char *name, const char *val) {
    char path[128];
    snprintf(path, sizeof path, "/sys/module/yeetmouse/parameters/%s", name);
    int fd = open(path, O_WRONLY);
    if (fd < 0 || write(fd, val, strlen(val)) < 0) { perror(name); exit(1); }
    close(fd);
}

static void emit(int type, int code, int value) {
    struct input_event e = {.type = type, .code = code, .value = value};
    if (write(ui, &e, sizeof e) != sizeof e) perror("emit");
}

// Sends one report with x counts and returns what arrives, e.g. "X87 Y48 S"
static void report(int x, char *out, int *sum_x) {
    emit(EV_REL, REL_X, x);
    emit(EV_SYN, SYN_REPORT, 0);
    struct pollfd p = {ev, POLLIN, 0};
    struct input_event e;
    out[0] = 0;
    *sum_x = 0;
    while (poll(&p, 1, 200) > 0 && read(ev, &e, sizeof e) == sizeof e) {
        if (e.type == EV_SYN) strcat(out, "S ");
        else if (e.type == EV_REL) {
            sprintf(out + strlen(out), "%c%d ", e.code == REL_X ? 'X' : 'Y', e.value);
            if (e.code == REL_X) *sum_x += e.value;
        }
    }
}

static void apply(void) {
    char out[256];
    int x;
    param("update", "1");
    usleep(1100000);  // the driver reads new parameters at most once a second
    report(1, out, &x);
    usleep(20000);
}

static void check(const char *what, int ok, const char *got) {
    printf("RESULT %s %s [%s]\n", ok ? "PASS" : "FAIL", what, got);
    fflush(stdout);
    failed += !ok;
}

int main(void) {
    char out[256], name[64], path[320];
    int x;
    ui = open("/dev/uinput", O_WRONLY);
    ioctl(ui, UI_SET_EVBIT, EV_KEY);
    ioctl(ui, UI_SET_KEYBIT, BTN_LEFT);
    ioctl(ui, UI_SET_EVBIT, EV_REL);
    ioctl(ui, UI_SET_RELBIT, REL_X);
    ioctl(ui, UI_SET_RELBIT, REL_Y);
    struct uinput_setup s = {.id = {BUS_USB, 1, 1, 1}, .name = "test mouse"};
    ioctl(ui, UI_DEV_SETUP, &s);
    if (ioctl(ui, UI_DEV_CREATE) < 0) { perror("uinput"); return 1; }
    ioctl(ui, UI_GET_SYSNAME(sizeof name), name);
    sleep(1);
    snprintf(path, sizeof path, "/sys/devices/virtual/input/%s", name);
    DIR *d = opendir(path);
    struct dirent *de;
    while (d && (de = readdir(d)))
        if (!strncmp(de->d_name, "event", 5)) {
            snprintf(path, sizeof path, "/dev/input/%s", de->d_name);
            ev = open(path, O_RDONLY);
        }
    if (ev <= 0) { puts("no event node"); return 1; }

    // Rotation adds a Y axis to a horizontal report: it must stay inside the same frame
    param("AccelerationMode", "0");
    param("RotationAngle", "0.5");
    apply();
    report(100, out, &x);
    check("rotated report is one frame", !strcmp(out, "X88 Y48 S ") || !strcmp(out, "X87 Y48 S "), out);
    usleep(20000);
    report(100, out, &x);
    check("second rotated report is one frame", strchr(out, 'S') == strrchr(out, 'S') && out[strlen(out) - 2] == 'S', out);

    // Linear 0.1: 100 counts after a long pause count as 100 ms, so 1 + 0.1 * 1 -> 110
    param("RotationAngle", "0");
    param("Acceleration", "0.1");
    param("UseSmoothing", "0");
    param("AccelerationMode", "1");
    apply();
    // report() waits 200 ms for events, so the gaps are about 3.2 s and 4.3 s (past the 32-bit wrap)
    for (int pause_us = 2999000, i = 0; i < 2; i++, pause_us = 4100000) {
        usleep(pause_us);
        report(100, out, &x);
        check(i ? "after a 4.3 s pause" : "after a 3 s pause", x >= 109 && x <= 111, out);
    }

    // Upstream #114: this Power set divided with a quotient that does not fit
    param("Exponent", "0.05");
    param("Acceleration", "0.5");
    param("Midpoint", "0");
    param("Motivity", "3");
    param("UseSmoothing", "1");
    param("AccelerationMode", "2");
    puts("RESULT ..... applying the Power set from #114");
    fflush(stdout);
    apply();
    report(100, out, &x);
    check("survives the #114 parameter set", x > 0, out);

    printf("RESULT done, %d failed\n", failed);
    return failed;
}
