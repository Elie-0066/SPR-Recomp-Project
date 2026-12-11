/* The gyro zero-drift correction of runtime/motion_fusion.c, on synthetic samples. Build and run from the repository
 * root with the MSYS2 UCRT64 Clang:
 *   clang -std=gnu11 -O1 -Iruntime tests/motion_fusion.c -o build/tests/motion_fusion.exe && build/tests/motion_fusion.exe
 */
#include "../runtime/motion_fusion.c"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>

void plat_mutex_init(PlatMutex *m) { m->p = NULL; }
void plat_mutex_lock(PlatMutex *m) { assert(!m->p); m->p = m; }
void plat_mutex_unlock(PlatMutex *m) { assert(m->p); m->p = NULL; }
void plat_mutex_lock_shared(PlatMutex *m) { plat_mutex_lock(m); }
void plat_mutex_unlock_shared(PlatMutex *m) { plat_mutex_unlock(m); }
void plat_once(PlatOnce *o, void (*fn)(void *), void *arg) { (void)o; fn(arg); }
void rt_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
}
_Noreturn void rt_fatal(const char *fmt, ...) { (void)fmt; abort(); }

static const double down[3] = {0, 0, -1};
static uint64_t t = 1000000000ull;

static void feed(MotionFusion *m, const double gyro[3], int samples) {
    for (int i = 0; i < samples; i++) motion_feed(m, down, gyro, t += 4000000);
}

static double angle_z(MotionFusion *m) {
    MotionState s;
    assert(motion_read(m, &s, 1, t + 1000000) == 1);
    return s.angle[2];
}

int main(void) {
    int fails = 0;
    // A controller lying flat whose gyro reads 0.03 rad/s about z: after 3 s at rest the bias is learnt, and 4 s more
    // turn the angle by almost nothing (uncorrected, 0.03 rad/s for 4 s is 0.019 revolutions).
    MotionFusion *m = motion_new();
    const double bias[3] = {0, 0, 0.03}, turn[3] = {0, 0, M_PI / 2 + 0.03};
    feed(m, bias, 750);
    double a0 = angle_z(m);
    feed(m, bias, 1000);
    double drift = angle_z(m) - a0;
    printf("at rest with a 0.03 rad/s bias: %.5f rev in 4 s\n", drift);
    fails += fabs(drift) >= 0.002;
    // A real turn of 90 degrees a second afterwards still reads a quarter turn in a second.
    double a1 = angle_z(m);
    feed(m, turn, 250);
    double quarter = angle_z(m) - a1;
    printf("quarter turn after learning: %.5f rev\n", quarter);
    fails += fabs(quarter - 0.25) >= 0.003;

    // A steady turn is not still: 90 degrees a second for 5 s teaches no bias.
    MotionFusion *s = motion_new();
    const double steady[3] = {0, 0, M_PI / 2};
    feed(s, steady, 1250);
    double b0 = angle_z(s);
    feed(s, steady, 250);
    double steady_turn = angle_z(s) - b0;
    printf("steady turn: %.5f rev in 1 s (bias %.5f rad/s)\n", steady_turn, s->bias[2]);
    fails += fabs(steady_turn - 0.25) >= 0.001 || s->bias[2] != 0;

    // A hand holding it trembles: 0.05 rad/s of noise around a 0.03 rad/s bias teaches nothing.
    MotionFusion *h = motion_new();
    srand(1);
    for (int i = 0; i < 2500; i++) {
        double g[3];
        for (int k = 0; k < 3; k++) g[k] = bias[k] + 0.05 * (2.0 * rand() / RAND_MAX - 1);
        motion_feed(h, down, g, t += 4000000);
    }
    printf("trembling hand: bias %.5f rad/s after 10 s\n", h->bias[2]);
    fails += fabs(h->bias[2]) >= 0.0005;

    // The same hand with a bias about x, the tilt: gravity shows it, so after 60 s it is gone although the controller
    // never rested, and a real tilt and back still ends where it began.
    MotionFusion *p = motion_new();
    for (int i = 0; i < 15000; i++) {
        double g[3] = {0.03, 0, 0}, a[3] = {0, 0, -1};
        for (int k = 0; k < 3; k++) g[k] += 0.05 * (2.0 * rand() / RAND_MAX - 1), a[k] += 0.04 * (2.0 * rand() / RAND_MAX - 1);
        motion_feed(p, a, g, t += 4000000);
    }
    printf("trembling hand, tilt bias: %.5f rad/s left of 0.03 after 60 s\n", 0.03 - p->bias[0]);
    fails += fabs(0.03 - p->bias[0]) >= 0.004;
    MotionFusion *q = motion_new();
    double pitch = 0;
    for (int i = 0; i < 15000; i++) {   // +-30 degrees every 4 s, no bias
        double rate = 0.8 * cos(i * 0.004 * M_PI / 2), g[3] = {rate, 0, 0};
        pitch += rate * 0.004;
        double a[3] = {0, -sin(pitch), -cos(pitch)};
        motion_feed(q, a, g, t += 4000000);
    }
    printf("tilting without a bias: learnt %.5f rad/s\n", q->bias[0]);
    fails += fabs(q->bias[0]) >= 0.004;

    // Another controller: the bias is forgotten.
    motion_bias_reset(m);
    fails += m->bias[2] != 0;
    printf(fails ? "motion_fusion: %d FAILED\n" : "motion_fusion: ok\n", fails);
    return fails != 0;
}
