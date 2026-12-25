/**
  **************************************************************************
  * @file     atlink_offline.h
  * @brief    offline programming: KEY1 programs the image stored on the
  *           DropDAP drive into the target with the drive's .FLM algorithm
  **************************************************************************
  */

#ifndef __ATLINK_OFFLINE_H
#define __ATLINK_OFFLINE_H

#ifdef __cplusplus
extern "C" {
#endif

/* result codes, also the number of LED4/LED5 flashes after a failure */
#define OFFLINE_OK                       0
#define OFFLINE_ERR_FILES                1   /* no .FLM or no .HEX/.BIN on the drive */
#define OFFLINE_ERR_FLM                  2   /* .FLM unusable */
#define OFFLINE_ERR_CONNECT              3   /* target does not answer on swd, or stopped answering */
#define OFFLINE_ERR_ALGO                 4   /* halt / algorithm load / Init failed */
#define OFFLINE_ERR_ERASE                5
#define OFFLINE_ERR_PROGRAM              6
#define OFFLINE_ERR_VERIFY               7
#define OFFLINE_ERR_IMAGE                8   /* bad hex, or data outside the flash */
#define OFFLINE_ERR_DETECT               9   /* no .FLM in the root and chip not recognised */

void atlink_offline_init(void);
/* call from the main loop, whether or not usb is connected */
void atlink_offline_task(void);

#ifdef __cplusplus
}
#endif

#endif
