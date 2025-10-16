#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <stdio.h>
#include <stdlib.h>
#include <modem/nrf_modem_lib.h>
#include <modem/lte_lc.h>
#include <modem/modem_info.h>
#include <nrf_modem_at.h>
#include <date_time.h>
#include <zephyr/net/socket.h>
#include <string.h>
#include <stdint.h>
#include <zephyr/posix/time.h>
#include <zephyr/posix/sys/time.h>
#include <zephyr/posix/unistd.h>  
#include <nrfx_clock.h>

#define NTP_SERVER "time.aws.com"
#define NTP_PORT 123
#define NTP_TIMESTAMP_DELTA 2208988800ull

// Global variables used by the Newlib C Library Time Functions
extern long _timezone;
extern int _daylight;
extern char *_tzname[2];

void print_modem_info(enum modem_info info)
{
	int len;
	char buf[80];

	switch (info) {
		case MODEM_INFO_RSRP:
			printk("Signal Strength: ");
			break;
		case MODEM_INFO_IP_ADDRESS:
			printk("IP Addr: ");
			break;
		case MODEM_INFO_FW_VERSION:
			printk("Modem FW Ver: ");
			break;
		case MODEM_INFO_ICCID:
			printk("SIM ICCID: ");
			break;
		case MODEM_INFO_IMSI:
			printk("IMSI: ");
			break;
		case MODEM_INFO_IMEI:
			printk("IMEI: ");
			break;
		case MODEM_INFO_DATE_TIME:
			printk("Network Date/Time: ");
			break;
		case MODEM_INFO_APN:
			printk("APN: ");
			break;
		default:
			printk("Unsupported: ");
			break;
	}

	len = modem_info_string_get(info, buf, 80);
	if (len > 0) {
		printk("%s\n",buf);
    	//printk("%s (%d bytes)\n",buf,len);
	} else {
		printk("Error\n");
	}
}

void print_UTC_time(void)
{
	// The Nordic Date-Time library will set the zephyr operating system time, 
	// hence we can use standard POSIX functions to display time.
	struct timespec tp;
	struct tm timeinfo;
	char buf[50];

	if (clock_gettime(CLOCK_REALTIME, &tp) == 0) {
		gmtime_r(&tp.tv_sec, &timeinfo);
		printk("UTC Time: %s", asctime_r(&timeinfo, buf));
	} else {
		printk("Error obtaining time\n");
	}
}

static void date_time_event_handler(const struct date_time_evt *evt)
{
	switch (evt->type) {
		case DATE_TIME_OBTAINED_MODEM:
			printk("Date/Time obtained from modem, ");
			break;
		case DATE_TIME_OBTAINED_NTP:
			printk("Date/Time obtained from NTP, ");
			break;
		case DATE_TIME_OBTAINED_EXT:
			printk("Date/Time externally set (manual), ");
			break;
		case DATE_TIME_NOT_OBTAINED:
			printk("Date/Time unable to be obtained, ");
			break;
		default:
			break;
	}
	print_UTC_time();
}

int get_ntp_time_ms(int64_t *ntp_time_ms)
{
    struct sockaddr_in server_addr;
    int sock;
    uint8_t packet[48] = {0};

    packet[0] = 0x1B;

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) return -1;

    struct timeval timeout;
    timeout.tv_sec = 25;
    timeout.tv_usec = 0;
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        printk("Error setting socket timeout\n");
        close(sock);
        return -1;
    }

    // DNS resolution for pool.ntp.org
    struct addrinfo hints = {0};
    struct addrinfo *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    int err = getaddrinfo(NTP_SERVER, NULL, &hints, &res);
    if (err != 0 || res == NULL) {
        printk("DNS lookup failed for %s\n", NTP_SERVER);
        close(sock);
        return -1;
    }

    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(NTP_PORT);
    server_addr.sin_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    freeaddrinfo(res);

    if (sendto(sock, packet, sizeof(packet), 0, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        close(sock);
        return -1;
    }

    struct sockaddr_in from_addr;
    socklen_t from_len = sizeof(from_addr);
    int recv_len = recvfrom(sock, packet, sizeof(packet), 0, (struct sockaddr *)&from_addr, &from_len);
    close(sock);
    if (recv_len < 0) return -1;

    uint32_t seconds = (packet[40] << 24) | (packet[41] << 16) | (packet[42] << 8) | packet[43];
    uint32_t fraction = (packet[44] << 24) | (packet[45] << 16) | (packet[46] << 8) | packet[47];
    uint32_t ms = (uint32_t)(((uint64_t)fraction * 1000) >> 32);

    *ntp_time_ms = ((int64_t)(seconds - NTP_TIMESTAMP_DELTA)) * 1000 + ms;
    return 0;
}

int get_ntp_time_ms_with_rtt(int64_t *ntp_time_ms, double *rtt_ms, double *offset_ms, double *T4, double *SS_CR)
{
    struct sockaddr_in server_addr;
    int sock;
    uint8_t packet[48] = {0};

    packet[0] = 0x1B; // NTP client request

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
		printk("Error creating socket\n");
        return -1;
    }

    struct timeval timeout = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    // Resolve server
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

	// Print server IP address
	char ip_str[INET_ADDRSTRLEN];
	inet_ntop(AF_INET, &server_addr.sin_addr, ip_str, sizeof(ip_str));
	printk("NTP Server IP: %s\n", ip_str);

    struct timespec send_time, recv_time;

    // T1: client send time
    //clock_gettime(CLOCK_MONOTONIC, &send_time);
	clock_gettime(CLOCK_REALTIME, &send_time);
    sendto(sock, packet, sizeof(packet), 0, (struct sockaddr *)&server_addr, sizeof(server_addr));

    struct sockaddr_in from_addr;
    socklen_t from_len = sizeof(from_addr);
    int recv_len = recvfrom(sock, packet, sizeof(packet), 0, (struct sockaddr *)&from_addr, &from_len);

    // T4: client receive time
    //clock_gettime(CLOCK_MONOTONIC, &recv_time);
	clock_gettime(CLOCK_REALTIME, &recv_time);
    close(sock);
    if (recv_len < 0) {
        printk("Error receiving NTP response\n");
        return -1;
    }

    // Convert to doubles (fractional seconds)
    // double offset = get_realtime_monotonic_offset();
	// double T1 = (send_time.tv_sec + send_time.tv_nsec / 1e9) + offset;
	// double T4 = (recv_time.tv_sec + recv_time.tv_nsec / 1e9) + offset;
	double T1 = (send_time.tv_sec + send_time.tv_nsec / 1e9);
	*T4 = (recv_time.tv_sec + recv_time.tv_nsec / 1e9);

    // Parse NTP timestamps (T2, T3)
    uint32_t rx_sec = (packet[32] << 24) | (packet[33] << 16) | (packet[34] << 8) | packet[35];
    uint32_t rx_frac = (packet[36] << 24) | (packet[37] << 16) | (packet[38] << 8) | packet[39];
    double T2 = ((double)rx_sec - NTP_TIMESTAMP_DELTA) + ((double)rx_frac / (double)(1ULL << 32));

    uint32_t tx_sec = (packet[40] << 24) | (packet[41] << 16) | (packet[42] << 8) | packet[43];
    uint32_t tx_frac = (packet[44] << 24) | (packet[45] << 16) | (packet[46] << 8) | packet[47];
    double T3 = ((double)tx_sec - NTP_TIMESTAMP_DELTA) + ((double)tx_frac / (double)(1ULL << 32));

    // Compute RTT and offset (ms)
    *rtt_ms = ((*T4 - T1) - (T3 - T2)) * 1000.0;
	*SS_CR = (*T4 - T3) * 1000;
    //*offset_ms = (((T2 - T1) + (*T4 - T3)) / 2.0) * 1000.0;
	*offset_ms = (((T2 - T1) + (T3 - *T4)) / 2.0) * 1000.0;

    // Return NTP server time (ms since epoch)
    *ntp_time_ms = (int64_t)(T3 * 1000);

	// Print all the T1, T2, T3 and T4 times
	printf("T1 (send):			%lf\n", T1*1000);
	printf("T2 (recv server):		%lf\n", T2*1000);
	printf("T3 (send server):		%lf\n", T3*1000);
	printf("T4 (recv):			%lf\n", *T4*1000);

	// Differences between T1, T2, T3 and T4
	printf("T4 - T1 (client recv - client send):	%.3f ms\n", (*T4 - T1)*1000);
	printf("T2 - T1 (server recv - client send):	%.3f ms\n", (T2 - T1)*1000);
	printf("T3 - T2 (server send - server recv):	%.3f ms\n", (T3 - T2)*1000);
	printf("T4 - T3 (client recv - server send):	%.3f ms\n", (*T4 - T3)*1000);
	
    return 0;
}

int main(void)
{
	int err;
	char buf[50];

	printk("\nnRF9160 Basic Networking Example (%s)\n", CONFIG_BOARD);

	err = nrf_modem_lib_init();
	if (err) {
		printk("Modem initialization failed, err %d\n", err);
		return -1;
	}

	err = lte_lc_init();
	if (err) printk("MODEM: Failed initializing LTE Link controller, error: %d\n", err);

	err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_ACTIVATE_UICC);
	if (err) printk("MODEM: Failed enabling UICC power, error: %d\n", err);
	k_msleep(100);
	
	err = modem_info_init();
	if (err) printk("MODEM: Failed initializing modem info module, error: %d\n", err);

	print_modem_info(MODEM_INFO_FW_VERSION);
	print_modem_info(MODEM_INFO_IMEI);
	print_modem_info(MODEM_INFO_ICCID);
	printk("\n");

	// We have enabled CONFIG_DATE_TIME_MODEM (use modem as date/time source) and
	// CONFIG_DATE_TIME_AUTO_UPDATE to trigger date-time update automatically when
	// LTE is connected. The event handler will show when we be obtain a time fix.
	// date_time_register_handler(date_time_event_handler);

	printk("Waiting for network... ");
	err = lte_lc_init_and_connect();
	if (err) {
		printk("Failed to connect to the LTE network, err %d\n", err);
		return -1;
	}
	printk("OK\n");
	print_modem_info(MODEM_INFO_APN);
	print_modem_info(MODEM_INFO_IP_ADDRESS);
	print_modem_info(MODEM_INFO_DATE_TIME);
	print_modem_info(MODEM_INFO_RSRP);

	// Wait for device to obtain an initial valid date time
	// How this time is obtained depends on the configuration of the Date-Time library.
	// It can be from the LTE network (CONFIG_DATE_TIME_MODEM) or from NTP (CONFIG_DATE_TIME_NTP).
	// If both are enabled, the modem time will be used first, then NTP.
	// date_time_update_async(NULL);
	// while (!date_time_is_valid());
	
	// Query Modem result only used for display purposes
	err = nrf_modem_at_cmd(buf, 50, "AT+CCLK?");
	if (err == 0) printf("Response %s\n",buf);
	int cclk_tz = atoi(&buf[25]);
	printf("AT+CCLK? Timezone Offset %d\n", cclk_tz);
	
	putenv("TZ=GMT+2:00");
	tzset();
	
	printf("timezone = %ld\n",_timezone);
	printf("daylight %d\n",_daylight);
	printf("tz %s\n",*_tzname);
	printk("----Setup done -------------\n\n");


	// Set system clock from NTP once before main loop
	// just to be sure we compare against NTP time and not the modem time.

    int64_t ntp_time_ms;
    printk("Getting initial NTP time to set system clock...\n");
    if (get_ntp_time_ms(&ntp_time_ms) == 0) {
        struct timespec ntp_ts;
        ntp_ts.tv_sec = ntp_time_ms / 1000;
        ntp_ts.tv_nsec = (ntp_time_ms % 1000) * 1000000;
        if (clock_settime(CLOCK_REALTIME, &ntp_ts) == 0) {
            printk("System clock set from NTP time.\n");
        } else {
            printk("Failed to set system clock from NTP.\n");
        }
    } else {
        printk("Failed to get NTP time for initial clock set.\n");
    }

	// take system time from the clock gained from the modem
	struct timespec tp_before_ntp;
	struct timespec tp_after_ntp;
	struct timespec ntp_ts;
	int64_t sys_time_ms_before_ntp = 0;
	int64_t sys_time_ms_after_ntp = 0;
	struct tm timeinfo_before_ntp;
	struct tm timeinfo_after_ntp;
	int64_t expected_ntp_time_ms = 0;
	int64_t ntp_time_mss = 0;
	int64_t diff_sys_exp = 100; // Set these to a large value to not trick the loop exit condition
	int64_t diff_sys_ntp = 100;
	int64_t duration = 0;
	double rtt_ms;
	double offset_ms;
	double T4;
	uint8_t redos;
	uint64_t sync_timer = 0;
	uint64_t sync_timer_diff = 0;
	double T4_to_sys_time = 0;
	double SS_CR = 0;

	int64_t max_duration = 600;
	int64_t max_diff = 20;
	int64_t max_rtt = 200; // max 200 ms roundtrip time
	uint8_t max_redos = 1;
	int64_t min_sync_time_ms = 3600000; // minimum time between syncs 1 hour
	
	// now we lookup the NTP time and compare it with the system time which was set at boot and compute the difference.
	// the clock will be updated automatically by the Date-Time library every 4 hours (default) or based on CONFIG_DATE_TIME_UPDATE_INTERVAL_SECONDS.
	while(1) {

		printk("Getting NTP time...\n");

		// Test whether the system time is still running correctly after sleeping
		redos = 0;
		do
		{
			// Before we do the NTP lookup we get the current system time
			clock_gettime(CLOCK_REALTIME, &tp_before_ntp);
			sys_time_ms_before_ntp = ((int64_t)tp_before_ntp.tv_sec) * 1000 + tp_before_ntp.tv_nsec / 1000000;
			if (get_ntp_time_ms_with_rtt(&ntp_time_ms, &rtt_ms, &offset_ms, &T4, &SS_CR) == 0)
			{
				// Calculate the expected system time based on the offset
				// expected_ntp_time_ms = ntp_time_ms + rtt_ms/2 + offset_ms;
				expected_ntp_time_ms = ntp_time_ms + SS_CR + offset_ms;

				// Get the actual system time after NTP lookup
				clock_gettime(CLOCK_REALTIME, &tp_after_ntp);
				sys_time_ms_after_ntp = ((int64_t)tp_after_ntp.tv_sec) * 1000 + tp_after_ntp.tv_nsec / 1000000;

				if (abs(rtt_ms) > max_rtt) {
					printf("rtt_ms %.3f too large, redo NTP lookup\n", rtt_ms);
					printk("Before: %lld ms, After: %lld ms\n", sys_time_ms_before_ntp, sys_time_ms_after_ntp);
					diff_sys_exp = max_diff + 1; // force a redo
					k_msleep(10 * 1000);
					redos++;
					continue;
				}

				// Calculate the time from setting T4 to after NTP System time
				T4_to_sys_time = sys_time_ms_after_ntp - T4*1000;
				expected_ntp_time_ms = expected_ntp_time_ms + T4_to_sys_time;
								
				// Calculate the difference between system time and expected ntp or NTP time
				diff_sys_exp = sys_time_ms_after_ntp - expected_ntp_time_ms;
				diff_sys_ntp = sys_time_ms_after_ntp - ntp_time_ms;
				
				sync_timer_diff = sys_time_ms_after_ntp - sync_timer;

				if (sync_timer_diff > min_sync_time_ms) {
					sync_timer = sys_time_ms_after_ntp;
					if (sys_time_ms_after_ntp > ntp_time_ms) {
						printk("!!!Set system clock to EXPECTED time!!! ");
						ntp_ts.tv_sec = expected_ntp_time_ms / 1000;
						ntp_ts.tv_nsec = (expected_ntp_time_ms % 1000) * 1000000;
						
					} else {
						printk("!!!Set system clock set to NTP time.!!! ");
						ntp_ts.tv_sec = (ntp_time_ms + (int64_t)T4_to_sys_time) / 1000;
						ntp_ts.tv_nsec = ((ntp_time_ms + (int64_t)T4_to_sys_time) % 1000) * 1000000;
					}

					if (clock_settime(CLOCK_REALTIME, &ntp_ts) == 0) {
						clock_gettime(CLOCK_REALTIME, &tp_after_ntp);
						printk("And set to %lld ms since epoch\n", ((int64_t)tp_after_ntp.tv_sec) * 1000 + tp_after_ntp.tv_nsec / 1000000);
					} else {
						printk("Failed to set system clock from NTP.\n");
					}
				}

				printk("System time before NTP req:	%lld ms since epoch\n", sys_time_ms_before_ntp);
				printk("System time after NTP req: 	%lld ms since epoch\n", sys_time_ms_after_ntp);
				printk("Duration NTP lookup: 		%lld ms\n", sys_time_ms_after_ntp - sys_time_ms_before_ntp);
				printk("NTP Time:                	%lld ms since epoch\n", ntp_time_ms);
				printf("RTT:                     	%.3f ms\n", rtt_ms);
				printf("Offset:                  	%.3f ms\n", offset_ms);
				printf("SS_CR:                  	%.3f ms\n", SS_CR);
				printf("From T4 to sys time:    	%.3f ms\n", T4_to_sys_time);
				printk("Expected NTP time:    		%lld ms since epoch\n", expected_ntp_time_ms);
				printk("Diff (Sys-NTP):         	%lld ms\n", diff_sys_ntp);
				printk("Diff (Sys-Expected):     	%lld ms\n", diff_sys_exp);
				printk("Diff (Expected-NTP):       	%lld ms\n", expected_ntp_time_ms - ntp_time_ms);
			}
			else
			{
				printk("Failed to get NTP time\n");
			}
			redos++;
			if (abs(diff_sys_exp) > max_diff) {
				k_msleep(10 * 1000); // sleep 10 seconds before next NTP query
			}
		} while (abs(diff_sys_exp) > max_diff && redos < max_redos);
		printk("redos:                		%d\n", redos);

		printf("\n");
		
		// Switch modem OFF during sleep to save power
		printk("Switching modem OFF for power saving...\n");
		err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_POWER_OFF);
		if (err) {
			printk("Failed to switch modem off, error: %d\n", err);
		}

		// Sleep for 1 minute with modem off
		k_msleep(1 * 60000);

		//first we print the current clock time to signal the start of an ntp lookup
		struct timespec tp;
		struct tm timeinfo;

		if (clock_gettime(CLOCK_REALTIME, &tp) == 0)
		{
				char timebuf[40];
				localtime_r(&tp.tv_sec, &timeinfo); // <-- This line is required!
				strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &timeinfo);
				printk("Update Trigger: %s\n", timebuf);
		}

		// Switch modem back ON and reconnect
		printk("Switching modem ON and reconnecting...\n");
		err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
		if (err) {
			printk("Failed to switch modem on, error: %d\n", err);
			continue;
		}
		
		// Reconnect to network with retry logic
		int retry_count = 0;
		while (retry_count < 3) {
			err = lte_lc_connect();
			if (err) {
				printk("Failed to reconnect to LTE network, error: %d (attempt %d/3)\n", err, retry_count + 1);
				retry_count++;
				if (retry_count < 3) {
					printk("Waiting 10 seconds before retry...\n");
					k_msleep(10000);
				}
			} else {
				break; // Success
			}
		}
		
		if (err) {
			printk("Failed to reconnect after 3 attempts, skipping this cycle\n");
			continue;
		}
		
		printk("Network reconnected successfully\n\n");
	}
	return 0;
}
