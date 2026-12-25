/**
  **************************************************************************
  * @file     atlink_desc.h
  * @brief    usb descriptors of the DropDAP composite device:
  *           interface 0/1: cdc acm (usart1 bridge)
  *           interface 2  : cmsis-dap v2 (vendor class, winusb)
  *           interface 3  : mass storage (w25q128, offline images)
  **************************************************************************
  */

#ifndef __ATLINK_DESC_H
#define __ATLINK_DESC_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usbd_core.h"

/* NOTE: 0x2E3C is Artery's vendor id, fine for bench use. a shipped product
   needs its own vid/pid. the pid differs from the plain cdc firmware (0x5740)
   because windows caches the "has ms os descriptor" answer per vid/pid. */
#define ATLINK_VENDOR_ID                 0x2E3C
#define ATLINK_PRODUCT_ID                0x57D0
/* bumped whenever the interface set changes, windows caches per bcdDevice too */
#define ATLINK_BCD_DEVICE                0x0102

#define ATLINK_MANUFACTURER_STRING       "DropDAP"
#define ATLINK_PRODUCT_STRING            "DropDAP CMSIS-DAP"
/* openocd / pyocd find the v2 interface by "CMSIS-DAP" in this string */
#define ATLINK_DAP_INTERFACE_STRING      "DropDAP CMSIS-DAP v2"
#define ATLINK_CONFIGURATION_STRING      "DropDAP Config"
#define ATLINK_CDC_FUNCTION_STRING       "DropDAP Virtual COM Port"
#define ATLINK_MSC_INTERFACE_STRING      "DropDAP Offline Disk"

/* extra string indices past the core's fixed ones (0..5); the core hands
   requests for them to the class setup handler */
#define ATLINK_STR_CDC                   6
#define ATLINK_STR_MSC                   7

/* interfaces */
#define ATLINK_CDC_CMD_INTERFACE         0x00
#define ATLINK_CDC_DATA_INTERFACE        0x01
#define ATLINK_DAP_INTERFACE             0x02
#define ATLINK_MSC_INTERFACE             0x03
#define ATLINK_NUM_INTERFACES            4

/* endpoints */
#define ATLINK_CDC_INT_EPT               0x82
#define ATLINK_CDC_BULK_IN_EPT           0x81
#define ATLINK_CDC_BULK_OUT_EPT          0x01
#define ATLINK_DAP_BULK_OUT_EPT          0x03
#define ATLINK_DAP_BULK_IN_EPT           0x83
#define ATLINK_MSC_BULK_IN_EPT           0x84
#define ATLINK_MSC_BULK_OUT_EPT          0x04

#define ATLINK_CDC_CMD_MAXPACKET_SIZE    0x08
#define ATLINK_CDC_MAXPACKET_SIZE        0x40
#define ATLINK_DAP_MAXPACKET_SIZE        0x40
#define ATLINK_MSC_MAXPACKET_SIZE        0x40

/* bRequest of the microsoft os 1.0 vendor requests, announced in string 0xEE */
#define ATLINK_MS_VENDOR_CODE            0x01

extern usbd_desc_handler atlink_desc_handler;

usbd_desc_t *atlink_get_ms_compat_id(void);
/* string descriptor for ATLINK_STR_x, NULL if unknown */
usbd_desc_t *atlink_get_extra_string(uint8_t index);
usbd_desc_t *atlink_get_ms_properties(void);

#ifdef __cplusplus
}
#endif

#endif
