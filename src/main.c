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
#include <nrf_modem_gnss.h>

#define NTP_SERVER "pool.ntp.org"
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
			printk("Date/Time externally set (manual/GPS), ");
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

static struct nrf_modem_gnss_pvt_data_frame pvt_data;
static bool gps_fix_valid = false;

static void gnss_event_handler(int event)
{
    switch (event) {
        case NRF_MODEM_GNSS_EVT_PVT:
            if (nrf_modem_gnss_read(&pvt_data, sizeof(pvt_data), NRF_MODEM_GNSS_DATA_PVT) == 0) {
                if (pvt_data.flags & NRF_MODEM_GNSS_PVT_FLAG_FIX_VALID) {
                    gps_fix_valid = true;
                } else {
                    gps_fix_valid = false;
                }
            }
            break;
        default:
            break;
    }
}

int get_gps_time_ms(int64_t *gps_time_ms)
{
    if (!gps_fix_valid || !(pvt_data.flags & NRF_MODEM_GNSS_PVT_FLAG_FIX_VALID)) {
        return -1; // No valid GPS fix
    }
    
    // Convert GPS time to Unix timestamp
    // GPS time starts from January 6, 1980, Unix time starts from January 1, 1970
    // Difference is 315964800 seconds (10 years + 2 leap days + 5 days)
    // Note: This is a simplified conversion, doesn't account for leap seconds
    struct tm gps_tm = {0};
    gps_tm.tm_year = pvt_data.datetime.year - 1900;
    gps_tm.tm_mon = pvt_data.datetime.month - 1;
    gps_tm.tm_mday = pvt_data.datetime.day;
    gps_tm.tm_hour = pvt_data.datetime.hour;
    gps_tm.tm_min = pvt_data.datetime.minute;
    gps_tm.tm_sec = pvt_data.datetime.seconds;
    
    time_t gps_time = mktime(&gps_tm);
    if (gps_time == -1) {
        return -1;
    }
    
    *gps_time_ms = ((int64_t)gps_time) * 1000 + pvt_data.datetime.ms;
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

	// Initialize GPS - TEMPORARILY DISABLED FOR TESTING
	/*
	err = nrf_modem_gnss_event_handler_set(gnss_event_handler);
	if (err) {
		printk("GPS: Failed to set event handler, error: %d\n", err);
	} else {
		printk("GPS: Event handler set successfully\n");
		
		// Start GPS
		err = nrf_modem_gnss_start();
		if (err) {
			printk("GPS: Failed to start, error: %d\n", err);
		} else {
			printk("GPS: Started successfully\n");
		}
	}
	*/
	printk("GPS: Temporarily disabled for testing\n");

	print_modem_info(MODEM_INFO_FW_VERSION);
	print_modem_info(MODEM_INFO_IMEI);
	print_modem_info(MODEM_INFO_ICCID);
	printk("\n");

	// We have enabled CONFIG_DATE_TIME_MODEM (use modem as date/time source) and
	// CONFIG_DATE_TIME_AUTO_UPDATE to trigger date-time update automatically when
	// LTE is connected. The event handler will show when we be obtain a time fix.
	date_time_register_handler(date_time_event_handler);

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
	while (!date_time_is_valid());

	// The Date-Time library obtains the LTE network time using the AT command +CCLK?
	// where the response is +CCLK: "yy/MM/dd,hh:mm:ss±zz". However it appears the library
	// ignores the timezone information (zz). Time zone indicates the difference, expressed 
	// in quarters of an hour, between the local time and UTC (value range from −48 to +48).
	//
	//		rc = nrf_modem_at_scanf("AT+CCLK?",
	//			"+CCLK: \"%u/%u/%u,%u:%u:%u",
	//			&date_time.tm_year,
	//			&date_time.tm_mon,
	//			&date_time.tm_mday,
	//			&date_time.tm_hour,
	//			&date_time.tm_min,
	//			&date_time.tm_sec
	//		);
	//
	// Ref: https://github.com/nrfconnect/sdk-nrf/blob/main/lib/date_time/date_time_modem.c

	// We can fetch our own copy using:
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
	
	
	while(1) {

				printk("Getting NTP time...\n");


				// now we lookup the NTP time and compare it with the system time which was set by the modem on connect to the network.

                int64_t ntp_time_ms;
                if (get_ntp_time_ms(&ntp_time_ms) == 0)
                {
                        // take system time from the clock gained from the modem
					    struct timespec tp;
                        clock_gettime(CLOCK_REALTIME, &tp);
                        int64_t sys_time_ms = ((int64_t)tp.tv_sec) * 1000 + tp.tv_nsec / 1000000;

                        // print the system time
						char timebuf[40];
                        struct tm timeinfo;
                        localtime_r(&tp.tv_sec, &timeinfo);
                        strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &timeinfo);
                        printk("System Time: %s.%03ld\n", timebuf, tp.tv_nsec / 1000000);

                        
						// print the NTP time
						time_t ntp_sec = ntp_time_ms / 1000;
                        int ntp_ms = ntp_time_ms % 1000;
                        struct tm ntp_tm;
                        localtime_r(&ntp_sec, &ntp_tm);
                        strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &ntp_tm);
                        printk("NTP Time:    %s.%03d\n", timebuf, ntp_ms);

                        // print the difference between system and NTP
						int64_t diff_ms = sys_time_ms - ntp_time_ms;
                        printk("Diff (Sys-NTP): %lld ms\n", diff_ms);
                }
                else
                {
                        printk("Failed to get NTP time\n");
                }

                // Get GPS time and compare - TEMPORARILY DISABLED
                printk("GPS time checking temporarily disabled\n");
                /*
                printk("Getting GPS time...\n");
                int64_t gps_time_ms;
                if (get_gps_time_ms(&gps_time_ms) == 0)
                {
                        // Get current system time for comparison
                        struct timespec tp;
                        clock_gettime(CLOCK_REALTIME, &tp);
                        int64_t sys_time_ms = ((int64_t)tp.tv_sec) * 1000 + tp.tv_nsec / 1000000;

                        // print the GPS time
                        time_t gps_sec = gps_time_ms / 1000;
                        int gps_ms = gps_time_ms % 1000;
                        struct tm gps_tm;
                        char timebuf[40];
                        localtime_r(&gps_sec, &gps_tm);
                        strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", &gps_tm);
                        printk("GPS Time:    %s.%03d\n", timebuf, gps_ms);

                        // print the differences
                        int64_t diff_sys_gps = sys_time_ms - gps_time_ms;
                        printk("Diff (Sys-GPS): %lld ms\n", diff_sys_gps);
                        
                        // // Compare GPS with NTP if both are available
                        // int64_t ntp_time_ms;
                        // if (get_ntp_time_ms(&ntp_time_ms) == 0) {
                        //     int64_t diff_gps_ntp = gps_time_ms - ntp_time_ms;
                        //     printk("Diff (GPS-NTP): %lld ms\n", diff_gps_ntp);
                        // }
                }
                else
                {
                        if (!gps_fix_valid) {
                            printk("GPS: No valid fix available\n");
                        } else {
                            printk("Failed to get GPS time\n");
                        }
                }
                */

                printf("\n");
                
                // Switch modem OFF during sleep to save power
                printk("Switching modem OFF for power saving...\n");
                err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_POWER_OFF);
                if (err) {
                    printk("Failed to switch modem off, error: %d\n", err);
                }
                
                // Sleep for 60 seconds with modem off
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
                
                // Reconnect to network
                err = lte_lc_connect();
                if (err) {
                    printk("Failed to reconnect to LTE network, error: %d\n", err);
                    continue;
                }
                
                printk("Network reconnected successfully\n\n");
        }
	return 0;
}
