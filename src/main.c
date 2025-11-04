#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <stdio.h>
#include <stdlib.h>

#include <modem/lte_lc.h>
#include <modem/modem_info.h>
#include <nrf_modem_at.h>
#include "ntp_sync.h"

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

int main(void)
{
    printk("\nnRF9160 NTP sync test (%s)\n", CONFIG_BOARD);

	int err;
	char buf[50];

	// Modem library is initialized automatically by Zephyr in NCS v2.2.0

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
	
	// Query Modem result only used for display purposes
	err = nrf_modem_at_cmd(buf, 50, "AT+CCLK?");
	if (err == 0) printf("Response %s\n",buf);
	int cclk_tz = atoi(&buf[25]);
	printf("AT+CCLK? Timezone Offset %d\n", cclk_tz);
	
	//putenv("TZ=GMT+2:00");
	//tzset();
	
	printf("timezone = %ld\n",_timezone);
	printf("daylight %d\n",_daylight);
	printf("tz %s\n",*_tzname);

	// First set the clock 
	err = set_clock_from_ntp();
	if (err) {
		printk("Initial clock set from NTP failed, err %d\n", err);
	} else {
		printk("Initial clock set from NTP successful\n");
	}
	printk("----Setup done -------------\n\n");

	while (1) {
		// Reconnect to network with retry logic
		int retry_count = 0;
		while (retry_count < 3) {
			err = lte_lc_connect();
			if (err) {
				printk("Failed to reconnect to LTE network, error: %d (attempt %d/3)\n", err, retry_count + 1);
				retry_count++;
				if (retry_count < 3) {
					printk("Switching off LTE modem...\n");
					err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_POWER_OFF);
					if (err) {
						printk("Failed to switch modem off, error: %d\n", err);
					}
					printk("Sleeping for 10 seconds before next retry...\n");
					k_sleep(K_SECONDS(10));
					printk("Switching modem ON and reconnecting...\n");
					err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
					if (err) {
						printk("Failed to switch modem on, error: %d\n", err);
						goto finally;
					}
				}
			} else {
				break; // Success
			}
		}
		
		if (err) {
			printk("Failed to reconnect after 3 attempts, skipping this cycle\n");
			goto finally;
		}

		printk("Network ready, performing NTP sync...\n");

		if (ntp_sync_perform() == 0) {
			printk("NTP sync successful!\n");
		} else {
			printk("NTP sync failed.\n");
		}

		goto finally;

	finally:

		printk("Switching off LTE modem...\n");
		err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_POWER_OFF);
		if (err) {
			printk("Failed to switch modem off, error: %d\n", err);
		}
		printk("Sleeping for 60 seconds before next sync...\n");
		k_sleep(K_SECONDS(60));
		printk("Switching modem ON and reconnecting...\n");
		err = lte_lc_func_mode_set(LTE_LC_FUNC_MODE_NORMAL);
		if (err) {
			printk("Failed to switch modem on, error: %d\n", err);
			continue;
		}
	}
}
