#include "ntp_sync.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/net/socket.h>
#include <zephyr/posix/time.h>
#include <zephyr/posix/sys/time.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#define NTP_SERVER "time.aws.com"
#define NTP_PORT 123
#define NTP_TIMESTAMP_DELTA 2208988800ull

// ---------- Data buffers ----------
#define MAX_SAMPLES 100   // store last 100 samples for analysis
#define MA_WINDOW   5     // moving average window size
static double time_buf[MAX_SAMPLES];
static double offset_buf[MAX_SAMPLES];
static int sample_count = 0;

// ---------- Kalman filter state ----------
static double kf_offset = 0.0;
static double kf_drift = 0.0;
static double P[2][2] = { {1,0}, {0,1} }; // covariance matrix

// tunable parameters
static const double Q_offset = 1e-6;  // process noise (offset)
static const double Q_drift  = 1e-9;  // process noise (drift)
static const double R_meas   = 5.0;   // measurement noise (ms^2)

// ---------- Sync timer ---------
static uint64_t sync_timer = 0;
static uint64_t sync_timer_diff = 0;
#define MIN_SYNC_TIME_MS 1800000 // minimum time between syncs 30 minutes

// Helper: add new sample
static void add_sample(double t_sec, double offset_ms) {
    if (sample_count < MAX_SAMPLES) {
        time_buf[sample_count] = t_sec;
        offset_buf[sample_count] = offset_ms;
        sample_count++;
    } else {
        // shift data (FIFO)
        memmove(time_buf, time_buf + 1, (MAX_SAMPLES - 1) * sizeof(double));
        memmove(offset_buf, offset_buf + 1, (MAX_SAMPLES - 1) * sizeof(double));
        time_buf[MAX_SAMPLES - 1] = t_sec;
        offset_buf[MAX_SAMPLES - 1] = offset_ms;
    }
}

// Estimator 1: Moving Average
static double estimator_moving_average(void) {
    if (sample_count == 0) return 0.0;

    int N = (sample_count < MA_WINDOW) ? sample_count : MA_WINDOW;
    double sum = 0.0;
    for (int i = sample_count - N; i < sample_count; i++) {
        sum += offset_buf[i];
    }
    return sum / N;
}

// Estimator : Linear Regression
static double estimator_linear_regression(double *drift_out) {
    if (sample_count < 2) {
        if (drift_out) *drift_out = 0.0;
        return offset_buf[sample_count - 1];
    }

    double sum_t = 0.0, sum_o = 0.0, sum_t2 = 0.0, sum_to = 0.0;
    for (int i = 0; i < sample_count; i++) {
        sum_t += time_buf[i];
        sum_o += offset_buf[i];
        sum_t2 += time_buf[i] * time_buf[i];
        sum_to += time_buf[i] * offset_buf[i];
    }

    double N = sample_count;
    double denom = (N * sum_t2 - sum_t * sum_t);
    if (fabs(denom) < 1e-12) {
        if (drift_out) *drift_out = 0.0;
        return offset_buf[sample_count - 1];
    }

    double a = (N * sum_to - sum_t * sum_o) / denom;  // drift rate (ms/s)
    double b = (sum_o - a * sum_t) / N;               // bias at t=0

    if (drift_out) *drift_out = a;
    return a * time_buf[sample_count - 1] + b;        // predicted offset now
}


// Estimator 3: Kalman Filter (2-state: offset, drift)
static double estimator_kalman(double dt, double measurement) {
    // Predict
    double F[2][2] = { {1, dt}, {0, 1} };
    double Q[2][2] = { {Q_offset, 0}, {0, Q_drift} };

    double x_pred[2] = {
        F[0][0]*kf_offset + F[0][1]*kf_drift,
        F[1][0]*kf_offset + F[1][1]*kf_drift
    };

    double P_pred[2][2];
    for (int i=0;i<2;i++){
        for (int j=0;j<2;j++){
            P_pred[i][j] = F[i][0]*P[0][j] + F[i][1]*P[1][j] + Q[i][j];
        }
    }

    // Update
    double H[2] = {1, 0}; // measure offset only
    double S = H[0]*(H[0]*P_pred[0][0] + H[1]*P_pred[1][0]) + R_meas;
    double K[2] = {
        (P_pred[0][0]*H[0] + P_pred[0][1]*H[1]) / S,
        (P_pred[1][0]*H[0] + P_pred[1][1]*H[1]) / S
    };

    double y = measurement - (H[0]*x_pred[0] + H[1]*x_pred[1]); // innovation

    kf_offset = x_pred[0] + K[0]*y;
    kf_drift  = x_pred[1] + K[1]*y;

    double I_KH[2][2] = {
        {1 - K[0]*H[0], -K[0]*H[1]},
        {-K[1]*H[0], 1 - K[1]*H[1]}
    };

    double newP[2][2];
    for (int i=0;i<2;i++){
        for (int j=0;j<2;j++){
            newP[i][j] = I_KH[i][0]*P_pred[0][j] + I_KH[i][1]*P_pred[1][j];
        }
    }
    memcpy(P, newP, sizeof(P));

    return kf_offset;
}

void ntp_add_measurement(double current_time_sec, double offset_ms, double *kf_est_out) {
    static double last_time_sec = 0.0;
    double dt = (sample_count > 0) ? (current_time_sec - last_time_sec) : 0.0;
    last_time_sec = current_time_sec;

    add_sample(current_time_sec, offset_ms);

    // compute all estimators
    double ma_est = estimator_moving_average();
    double drift_ls;
    double ls_est = estimator_linear_regression(&drift_ls);
    double kf_est = estimator_kalman(dt, offset_ms);
    if (kf_est_out) {
        *kf_est_out = kf_est;
    }
    double kf_drift = P[1][1]; // approximate drift uncertainty

    // print everything for plotting
    printf("t=%.1fs  raw=%.3f ms  MA=%.3f ms  LS=%.3f ms (drift=%.6f ms/s)  KF=%.3f ms (KF drift=%.6f)\n",
           current_time_sec, offset_ms, ma_est, ls_est, drift_ls, kf_est, kf_drift);
}


static int get_ntp_time_ms_with_rtt(int64_t *ntp_time_ms, double *rtt_ms, double *offset_ms, double *T4, double *SS_CR)
{
    struct sockaddr_in server_addr;
    int sock;
    uint8_t packet[48] = {0};
    packet[0] = 0x1B;

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        printk("Error creating socket\n");
        return -1;
    }

    struct timeval timeout = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    struct addrinfo hints = {0}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(NTP_SERVER, NULL, &hints, &res) != 0 || !res) {
        close(sock);
        printk("DNS lookup failed for %s\n", NTP_SERVER);
        return -1;
    }

    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(NTP_PORT);
    server_addr.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);

    struct timespec send_time, recv_time;
    clock_gettime(CLOCK_REALTIME, &send_time);
    sendto(sock, packet, sizeof(packet), 0, (struct sockaddr *)&server_addr, sizeof(server_addr));

    struct sockaddr_in from_addr;
    socklen_t from_len = sizeof(from_addr);
    int recv_len = recvfrom(sock, packet, sizeof(packet), 0, (struct sockaddr *)&from_addr, &from_len);
    clock_gettime(CLOCK_REALTIME, &recv_time);
    close(sock);

    if (recv_len < 0) {
        printk("Error receiving NTP response\n");
        return -1;
    }

    double T1 = send_time.tv_sec + send_time.tv_nsec / 1e9;
    *T4 = recv_time.tv_sec + recv_time.tv_nsec / 1e9;

    uint32_t rx_sec = (packet[32] << 24) | (packet[33] << 16) | (packet[34] << 8) | packet[35];
    uint32_t rx_frac = (packet[36] << 24) | (packet[37] << 16) | (packet[38] << 8) | packet[39];
    double T2 = ((double)rx_sec - NTP_TIMESTAMP_DELTA) + ((double)rx_frac / (1ULL << 32));

    uint32_t tx_sec = (packet[40] << 24) | (packet[41] << 16) | (packet[42] << 8) | packet[43];
    uint32_t tx_frac = (packet[44] << 24) | (packet[45] << 16) | (packet[46] << 8) | packet[47];
    double T3 = ((double)tx_sec - NTP_TIMESTAMP_DELTA) + ((double)tx_frac / (1ULL << 32));

    *rtt_ms = ((*T4 - T1) - (T3 - T2)) * 1000.0;
    *SS_CR = (*T4 - T3) * 1000.0;
    *offset_ms = (((T2 - T1) + (T3 - *T4)) / 2.0) * 1000.0;
    *ntp_time_ms = (int64_t)(T3 * 1000);

    return 0;
}

int set_clock_from_ntp(void)
{
    int64_t ntp_time_ms;
    double rtt_ms, offset_ms, T4, SS_CR;
    struct timespec ntp_ts;

    if (get_ntp_time_ms_with_rtt(&ntp_time_ms, &rtt_ms, &offset_ms, &T4, &SS_CR) != 0) {
        printk("NTP fetch failed.\n");
        return -1;
    }

    int64_t expected_ntp_ms = ntp_time_ms + SS_CR + offset_ms;

    ntp_ts.tv_sec = expected_ntp_ms / 1000;
    ntp_ts.tv_nsec = (expected_ntp_ms % 1000) * 1000000;
    if (clock_settime(CLOCK_REALTIME, &ntp_ts) == 0) {
        printk("System clock updated from NTP.\n");
    } else {
        printk("Failed to update system clock.\n");
        return -1;
    }

    printf("RTT: %.3f ms, Offset: %.3f ms, SS_CR: %.3f ms\n", rtt_ms, offset_ms, SS_CR);
    printk("NTP: %lld, Expected set time: %lld\n", ntp_time_ms, expected_ntp_ms);

    return 0;
}

int ntp_sync_perform(void)
{
    int64_t ntp_time_ms;
    double rtt_ms, offset_ms, T4, SS_CR;
    struct timespec tp_before, tp_after, ntp_ts;

    clock_gettime(CLOCK_REALTIME, &tp_before);
    int64_t sys_time_before = ((int64_t)tp_before.tv_sec) * 1000 + tp_before.tv_nsec / 1000000;

    if (get_ntp_time_ms_with_rtt(&ntp_time_ms, &rtt_ms, &offset_ms, &T4, &SS_CR) != 0) {
        printk("NTP sync failed.\n");
        return -1;
    }

    clock_gettime(CLOCK_REALTIME, &tp_after);
    int64_t sys_time_after = ((int64_t)tp_after.tv_sec) * 1000 + tp_after.tv_nsec / 1000000;
    double T4_to_sys_time = sys_time_after - T4 * 1000.0;
    int64_t expected_ntp_ms = ntp_time_ms + SS_CR + offset_ms + (int64_t)T4_to_sys_time;

    // Add measurement to estimators
    double current_time_sec = (double)sys_time_after / 1000.0;
    double kf_est;
    ntp_add_measurement(current_time_sec, offset_ms, &kf_est);

    // Define a KF expected time for setting the clock
    int64_t kf_expected_time_us = (ntp_time_ms + SS_CR + kf_est + T4_to_sys_time)*1000;
    int64_t kf_expected_time_ms = kf_expected_time_us / 1000;
    ntp_ts.tv_sec = expected_ntp_ms / 1000;
    ntp_ts.tv_nsec = (expected_ntp_ms % 1000) * 1000000;

    // Cognitive logic to decide on setting the clock
    sync_timer_diff = sys_time_after - sync_timer;

    if (sync_timer_diff > MIN_SYNC_TIME_MS) {
        sync_timer = sys_time_after;
        if (sys_time_after > ntp_time_ms) {
            // ntp_ts.tv_sec = expected_ntp_ms / 1000;
            // ntp_ts.tv_nsec = (expected_ntp_ms % 1000) * 1000000;

            ntp_ts.tv_sec = (kf_expected_time_us) / 1000000;
            ntp_ts.tv_nsec = (kf_expected_time_us % 1000000) * 1000;

        } else {
            ntp_ts.tv_sec = (ntp_time_ms + (int64_t)T4_to_sys_time) / 1000;
            ntp_ts.tv_nsec = ((ntp_time_ms + (int64_t)T4_to_sys_time) % 1000) * 1000000;
        }

        if (clock_settime(CLOCK_REALTIME, &ntp_ts) == 0) {
            clock_gettime(CLOCK_REALTIME, &tp_after);
            if (sys_time_after > ntp_time_ms) {
                //printk("Set to EXPECTED time ");
                printk("\t!Set to KF expected time ");
            } else {
                printk("\t!Set to NTP time ");
            }
            printk(" %lld ms!\n", ((int64_t)tp_after.tv_sec) * 1000 + tp_after.tv_nsec / 1000000);
        } else {
            printk("Failed to set system clock from NTP.\n");
        }
    }

    printf("RTT: %.3f ms, Offset: %.3f ms, SS_CR: %.3f ms\n", rtt_ms, offset_ms, SS_CR);
    printk("Sys before: %lld, Sys after: %lld, NTP: %lld\n", sys_time_before, sys_time_after, ntp_time_ms);
    printk("Expected set time: %lld, and diff with sys time: %lld\n", expected_ntp_ms, expected_ntp_ms - sys_time_after);
    printk("Kalman filter Expected set time: %lld, and diff with sys time: %lld\n", kf_expected_time_ms, kf_expected_time_ms - sys_time_after);
    return 0;
}
