/**
  **************************************************************************
  * @file     atlink_class.h
  * @brief    usb class handler of the DropDAP composite device (cdc + cmsis-dap v2 + msc)
  **************************************************************************
  */

#ifndef __ATLINK_CLASS_H
#define __ATLINK_CLASS_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usb_std.h"
#include "usbd_core.h"
#include "atlink_desc.h"
#include "atlink_msc_scsi.h"

typedef struct
{
  /* cdc */
  uint8_t cdc_rx_buff[ATLINK_CDC_MAXPACKET_SIZE];
  uint16_t cdc_rx_len;
  __IO uint8_t cdc_rx_ready;
  __IO uint8_t cdc_tx_completed;
  uint8_t cdc_cmd[8];
  uint8_t cdc_req;
  linecoding_type linecoding;
  __IO uint8_t linecoding_changed;

  /* cmsis-dap */
  uint8_t dap_rx_buff[ATLINK_DAP_MAXPACKET_SIZE];
  uint16_t dap_rx_len;
  __IO uint8_t dap_rx_ready;
  __IO uint8_t dap_tx_completed;

  /* mass storage, driven by atlink_msc_scsi.c */
  msc_type msc;

  uint32_t alt_setting;
} atlink_class_type;

extern usbd_class_handler atlink_class_handler;

/* cdc: one received packet, the out endpoint is re-armed by the call */
uint16_t atlink_cdc_get_rxdata(usbd_core_type *udev, uint8_t *buf);
error_status atlink_cdc_send_data(usbd_core_type *udev, uint8_t *buf, uint16_t len);
uint8_t atlink_cdc_tx_idle(usbd_core_type *udev);
/* returns 1 once after the host changed the line coding */
uint8_t atlink_cdc_get_linecoding(usbd_core_type *udev, linecoding_type *lc);

/* cmsis-dap: one request packet, the out endpoint is re-armed by the call */
uint16_t atlink_dap_get_request(usbd_core_type *udev, uint8_t *buf);
error_status atlink_dap_send_response(usbd_core_type *udev, uint8_t *buf, uint16_t len);
uint8_t atlink_dap_tx_idle(usbd_core_type *udev);

#ifdef __cplusplus
}
#endif

#endif
