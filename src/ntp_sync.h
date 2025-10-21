#ifndef NTP_SYNC_H
#define NTP_SYNC_H

#include <zephyr/kernel.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 
 * @brief Perform a full NTP synchronization using RTT and offset correction.
 * 
 * Assumes LTE modem is already connected and date/time libraries are available.
 * Prints detailed timing information and sets the system clock.
 *
 * @return 0 on success, negative error code otherwise.
 */
int ntp_sync_perform(void);

/** 
 * @brief Set the system clock from NTP without RTT correction.
 *
 * @return 0 on success, negative error code otherwise.
 */
int set_clock_from_ntp(void);

#ifdef __cplusplus
}
#endif

#endif /* NTP_SYNC_H */
