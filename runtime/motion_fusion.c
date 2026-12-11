// Adapted from MacNativeGames games/totk/runtime/motion_fusion.c @ b75be8cf (MIT, Copyright (c) 2026 MacNativeGames
// contributors).
// Six-axis sensor states (nn::hid::SixAxisSensorState) from gyro and accelerometer samples. Input per sample, in the
// Switch controller frame (x to the right, y toward the top edge, z out of the face): acceleration in G including
// gravity, as gravity reads (lying face up z = -1 G), and rotation rate in rad/s. Output per sample, as the Switch
// reports it: acceleration in G, angular velocity in revolutions per second, angle = the integrated revolutions per
// axis, direction = the controller's three axes in a reference frame whose z is up. The orientation is integrated from
// the gyro and, while the controller is not being accelerated (|a| within 15 % of 1 G), pulled toward the measured
// gravity (Mahony, gain 0.5/s: about 2 s), as the Switch's sensor fusion does; yaw has no reference and drifts with the
// gyro's bias. The newest MOTION_RING samples are kept; reads are newest first. A restart (StartSixAxisSensor) drops
// the samples before it: reads return nothing until the next sample, which starts a fresh frame and angle; sampling
// numbers go on. The feeding thread writes, guest threads read, both under the instance's SRW lock.
//
// Gyro bias. A gamepad's gyro reads a small rate at rest (often 0.5 to 2 degrees a second), and everything integrated
// from it drifts: the angle without end, the yaw of the direction, and so the game's motion aiming, which turns the view
// slowly away until the recentre button no longer brings it back (a report: "unable to reset vertical upwards tilt
// after a while"). The Switch removes that bias itself while the controller lies still (nn::hid's gyroscope zero-drift
// correction, on by default), so the game never sees it. Here too: when the gyro and the accelerometer both hold steady
// for a second (every axis within 0.02 rad/s of its quarter-second mean, the acceleration within 0.03 G of its mean
// and of 1 G), the rate it reads is taken as the bias, learnt with a one-second time constant and taken off every
// sample before anything uses it. Steadiness, not a small rate, marks rest, so a bias larger than any threshold is
// still found; a hand holding the controller trembles more than that and teaches nothing, and the slow turns of
// aiming are not still. A bias above 0.2 rad/s (11 degrees a second) is no bias but a turn, and is not learnt. The bias
// belongs to the controller: motion_bias_reset forgets it when the sensors come from another one.
//
// Gyro bias in the hand. A player who never lays the controller down never gives it that second of rest, so the tilt
// kept drifting in long sessions. Gravity tells two of the three axes apart from a real turn: a bias keeps pushing the
// orientation away from the measured down, always the same way, while a hand's own accelerations average out. The
// correction that pulls the orientation back is therefore also integrated into the bias (Mahony's integral term, gain
// BIAS_KI), only while the controller turns slowly and reads about 1 G. The rotation around gravity itself (the pan)
// shows nothing this way; the recentre button resets it.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "input.h"
#include "platform/platform.h"

enum { MOTION_RING = 64 };
#define STALE_NS 200000000ull   // no sample for 200 ms: no motion

struct MotionFusion {
    PlatMutex lock;
    MotionState ring[MOTION_RING];
    uint64_t produced, last_ns;
    uint64_t first;   // produced at the last restart: older samples are not read
    double R[3][3];   // controller -> reference; row i = reference axis i in controller coordinates
    double angle[3];
    int restart;
    double bias[3], gmean[3], amean[3], still_s;   // gyro bias in rad/s, the means rest is judged by, time held still
    int means, bias_logged;
};

MotionFusion *motion_new(void) {
    MotionFusion *m = calloc(1, sizeof *m);
    if (!m) rt_fatal("motion: out of memory");
    plat_mutex_init(&m->lock);
    m->restart = 1;
    return m;
}

static MotionFusion *global;

static void global_init(void *arg) {
    (void)arg;
    global = motion_new();
}

MotionFusion *motion_global(void) {
    static PlatOnce once = PLAT_ONCE_INIT;
    plat_once(&once, global_init, NULL);
    return global;
}

static double norm3(const double v[3]) { return sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
static void cross3(const double a[3], const double b[3], double out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}
// Rows, from the up row (the one the gravity correction keeps right).
static void orthonormalize(double R[3][3]) {
    double n = norm3(R[2]);
    for (int j = 0; j < 3; j++) R[2][j] /= n;
    double d = R[0][0] * R[2][0] + R[0][1] * R[2][1] + R[0][2] * R[2][2];
    for (int j = 0; j < 3; j++) R[0][j] -= d * R[2][j];
    n = norm3(R[0]);
    for (int j = 0; j < 3; j++) R[0][j] /= n;
    cross3(R[2], R[0], R[1]);
}
// A fresh orientation: z up against the measured gravity, x as close to the controller's x as that allows.
static void align_to(double R[3][3], const double acc[3]) {
    double n = norm3(acc), up[3] = {0, 0, 1}, x[3] = {1, 0, 0};
    if (n > 0.5)
        for (int j = 0; j < 3; j++) up[j] = -acc[j] / n;
    if (fabs(up[0]) > 0.9) { x[0] = 0; x[1] = 1; }
    memcpy(R[2], up, sizeof up);
    memcpy(R[0], x, sizeof x);
    orthonormalize(R);
}
// Body-frame rate: R = R * exp([w] dt), the rate plus the gravity pull.
#define BIAS_KI 0.03    // per s^2; with the gain of 0.5 the pull is overdamped (0.03 < 0.5^2 / 4)
#define BIAS_MAX 0.2    // rad/s, each axis
static void integrate(double R[3][3], const double gyro[3], const double acc[3], double dt, double bias[3]) {
    double w[3] = {gyro[0], gyro[1], gyro[2]}, n = norm3(acc);
    if (fabs(n - 1) < 0.15) {   // not being accelerated: turn the estimated down toward the measured one
        const double kp = 0.5;
        double measured[3] = {acc[0] / n, acc[1] / n, acc[2] / n}, estimated[3] = {-R[2][0], -R[2][1], -R[2][2]}, e[3];
        cross3(measured, estimated, e);
        for (int j = 0; j < 3; j++) w[j] += kp * e[j];
        if (fabs(n - 1) < 0.05 && norm3(gyro) < 0.6)
            for (int j = 0; j < 3; j++) bias[j] = fmax(-BIAS_MAX, fmin(BIAS_MAX, bias[j] - BIAS_KI * e[j] * dt));
    }
    double rate = norm3(w), theta = rate * dt;
    if (theta < 1e-12) return;
    double k[3] = {w[0] / rate, w[1] / rate, w[2] / rate}, s = sin(theta), c = 1 - cos(theta);
    double K[3][3] = {{0, -k[2], k[1]}, {k[2], 0, -k[0]}, {-k[1], k[0], 0}}, E[3][3], out[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double kk = 0;
            for (int q = 0; q < 3; q++) kk += K[i][q] * K[q][j];
            E[i][j] = (i == j) + s * K[i][j] + c * kk;
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            double v = 0;
            for (int q = 0; q < 3; q++) v += R[i][q] * E[q][j];
            out[i][j] = v;
        }
    memcpy(R, out, sizeof out);
    orthonormalize(R);
}

// Learns the bias while the controller rests (see the top of the file) and writes the rate without it to out.
static void zero_drift(MotionFusion *m, const double acc[3], const double gyro[3], double dt, double out[3]) {
    enum { STILL_S = 1 };
    const double still_rate = 0.02, still_acc = 0.03, max_bias = 0.2;
    if (!m->means) {
        memcpy(m->gmean, gyro, sizeof m->gmean);
        memcpy(m->amean, acc, sizeof m->amean);
        m->means = 1;
    }
    double k = fmin(1, dt / 0.25), an = norm3(acc);
    int still = fabs(an - 1) < still_acc;
    for (int i = 0; i < 3; i++) {
        m->gmean[i] += (gyro[i] - m->gmean[i]) * k;
        m->amean[i] += (acc[i] - m->amean[i]) * k;
        still &= fabs(gyro[i] - m->gmean[i]) < still_rate && fabs(acc[i] - m->amean[i]) < still_acc;
    }
    still &= norm3(m->gmean) < max_bias;
    m->still_s = still ? m->still_s + dt : 0;
    if (m->still_s >= STILL_S) {
        double b = fmin(1, dt / 1.0);
        for (int i = 0; i < 3; i++) m->bias[i] += (m->gmean[i] - m->bias[i]) * b;
        if (!m->bias_logged && m->still_s >= STILL_S + 3) {
            m->bias_logged = 1;
            rt_log("motion: gyro bias %.2f %.2f %.2f degrees/s learnt while the controller rested; removed from its "
                   "samples, as the Switch does", m->bias[0] * 180 / M_PI, m->bias[1] * 180 / M_PI,
                   m->bias[2] * 180 / M_PI);
        }
    }
    for (int i = 0; i < 3; i++) out[i] = gyro[i] - m->bias[i];
}

void motion_bias_reset(MotionFusion *m) {
    plat_mutex_lock(&m->lock);
    memset(m->bias, 0, sizeof m->bias);
    m->means = 0, m->still_s = 0, m->bias_logged = 0;
    plat_mutex_unlock(&m->lock);
}

void motion_feed(MotionFusion *m, const double acc[3], const double raw_gyro[3], uint64_t now) {
    plat_mutex_lock(&m->lock);
    double dt = m->last_ns && now > m->last_ns ? (double)(now - m->last_ns) / 1e9 : 0.004;
    if (dt > 0.05) dt = 0.004;   // a gap (no controller, sensors were off): no integration across it
    m->last_ns = now;
    double gyro[3];
    zero_drift(m, acc, raw_gyro, dt, gyro);
    if (m->restart) {
        align_to(m->R, acc);
        memset(m->angle, 0, sizeof m->angle);
        m->restart = 0;
    } else integrate(m->R, gyro, acc, dt, m->bias);
    MotionState *s = &m->ring[m->produced % MOTION_RING];
    *s = (MotionState){.delta_ns = (int64_t)(dt * 1e9), .sampling = (int64_t)m->produced + 1, .attributes = 1};
    for (int i = 0; i < 3; i++) {
        double rps = gyro[i] / (2 * M_PI);
        m->angle[i] += rps * dt;
        s->acc[i] = (float)acc[i];
        s->gyro[i] = (float)rps;
        s->angle[i] = (float)m->angle[i];
        for (int j = 0; j < 3; j++) s->dir[i * 3 + j] = (float)m->R[j][i];   // direction i = controller axis i in the reference frame
    }
    m->produced++;
    plat_mutex_unlock(&m->lock);
}

int motion_read(MotionFusion *m, MotionState *out, int max, uint64_t now) {
    if (max <= 0) return 0;
    int n = 0;
    plat_mutex_lock_shared(&m->lock);
    if (m->produced > m->first && (now < m->last_ns || now - m->last_ns < STALE_NS)) {
        uint64_t have = m->produced - m->first < MOTION_RING ? m->produced - m->first : MOTION_RING;
        n = (int)(have < (uint64_t)max ? have : (uint64_t)max);
        for (int i = 0; i < n; i++) out[i] = m->ring[(m->produced - 1 - (uint64_t)i) % MOTION_RING];
    }
    plat_mutex_unlock_shared(&m->lock);
    return n;
}

void motion_restart(MotionFusion *m) {
    plat_mutex_lock(&m->lock);
    m->restart = 1;
    m->first = m->produced;
    m->last_ns = 0;   // the first sample after the restart integrates nothing across the stop
    memset(m->angle, 0, sizeof m->angle);
    plat_mutex_unlock(&m->lock);
}
