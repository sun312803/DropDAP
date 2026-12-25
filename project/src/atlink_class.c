/**
  **************************************************************************
  * @file     atlink_class.c
  * @brief    usb class handler of the DropDAP composite device (cdc + cmsis-dap v2 + msc)
  *
  *           both functions share one class handler: requests are split by
  *           interface number, endpoint events by endpoint number.
  *           parts are based on the usb examples in the artery bsp, which is
  *           copyright (c) artery technology and under its own terms.
  **************************************************************************
  */

#include "usbd_core.h"
#include "usbd_sdr.h"
#include "atlink_class.h"
#include "atlink_desc.h"
#include "dap.h"

#define SET_CONTROL_LINE_STATE           0x22

static usb_sts_type class_init_handler(void *udev);
static usb_sts_type class_clear_handler(void *udev);
static usb_sts_type class_setup_handler(void *udev, usb_setup_type *setup);
static usb_sts_type class_ept0_tx_handler(void *udev);
static usb_sts_type class_ept0_rx_handler(void *udev);
static usb_sts_type class_in_handler(void *udev, uint8_t ept_num);
static usb_sts_type class_out_handler(void *udev, uint8_t ept_num);
static usb_sts_type class_sof_handler(void *udev);
static usb_sts_type class_event_handler(void *udev, usbd_event_type event);

static atlink_class_type atlink_struct =
{
  .linecoding = { 115200, 0, 0, 8 },
};

usbd_class_handler atlink_class_handler =
{
  class_init_handler,
  class_clear_handler,
  class_setup_handler,
  class_ept0_tx_handler,
  class_ept0_rx_handler,
  class_in_handler,
  class_out_handler,
  class_sof_handler,
  class_event_handler,
  &atlink_struct
};

msc_type *atlink_msc_data(void)
{
  return &atlink_struct.msc;
}

static atlink_class_type *get_pdata(void *udev)
{
  return (atlink_class_type *)((usbd_core_type *)udev)->class_handler->pdata;
}

static usb_sts_type class_init_handler(void *udev)
{
  usbd_core_type *pudev = (usbd_core_type *)udev;
  atlink_class_type *p = get_pdata(udev);

  usbd_ept_open(pudev, ATLINK_CDC_INT_EPT, EPT_INT_TYPE, ATLINK_CDC_CMD_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_CDC_BULK_IN_EPT, EPT_BULK_TYPE, ATLINK_CDC_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_CDC_BULK_OUT_EPT, EPT_BULK_TYPE, ATLINK_CDC_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_DAP_BULK_IN_EPT, EPT_BULK_TYPE, ATLINK_DAP_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_DAP_BULK_OUT_EPT, EPT_BULK_TYPE, ATLINK_DAP_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_MSC_BULK_IN_EPT, EPT_BULK_TYPE, ATLINK_MSC_MAXPACKET_SIZE);
  usbd_ept_open(pudev, ATLINK_MSC_BULK_OUT_EPT, EPT_BULK_TYPE, ATLINK_MSC_MAXPACKET_SIZE);

  p->cdc_rx_ready = 0;
  p->cdc_tx_completed = 1;
  p->dap_rx_ready = 0;
  p->dap_tx_completed = 1;
  p->alt_setting = 0;

  usbd_ept_recv(pudev, ATLINK_CDC_BULK_OUT_EPT, p->cdc_rx_buff, ATLINK_CDC_MAXPACKET_SIZE);
  usbd_ept_recv(pudev, ATLINK_DAP_BULK_OUT_EPT, p->dap_rx_buff, ATLINK_DAP_MAXPACKET_SIZE);

  /* arms the msc out endpoint for the first cbw */
  bot_scsi_init(udev);

  return USB_OK;
}

static usb_sts_type class_clear_handler(void *udev)
{
  usbd_core_type *pudev = (usbd_core_type *)udev;

  usbd_ept_close(pudev, ATLINK_CDC_INT_EPT);
  usbd_ept_close(pudev, ATLINK_CDC_BULK_IN_EPT);
  usbd_ept_close(pudev, ATLINK_CDC_BULK_OUT_EPT);
  usbd_ept_close(pudev, ATLINK_DAP_BULK_IN_EPT);
  usbd_ept_close(pudev, ATLINK_DAP_BULK_OUT_EPT);
  usbd_ept_close(pudev, ATLINK_MSC_BULK_IN_EPT);
  usbd_ept_close(pudev, ATLINK_MSC_BULK_OUT_EPT);

  return USB_OK;
}

static void cdc_class_request(usbd_core_type *pudev, atlink_class_type *p, usb_setup_type *setup)
{
  switch(setup->bRequest)
  {
    case SET_LINE_CODING:
      /* data stage arrives in class_ept0_rx_handler */
      p->cdc_req = SET_LINE_CODING;
      usbd_ctrl_recv(pudev, p->cdc_cmd, MIN(setup->wLength, sizeof(p->cdc_cmd)));
      break;
    case GET_LINE_CODING:
      p->cdc_cmd[0] = (uint8_t)p->linecoding.bitrate;
      p->cdc_cmd[1] = (uint8_t)(p->linecoding.bitrate >> 8);
      p->cdc_cmd[2] = (uint8_t)(p->linecoding.bitrate >> 16);
      p->cdc_cmd[3] = (uint8_t)(p->linecoding.bitrate >> 24);
      p->cdc_cmd[4] = p->linecoding.format;
      p->cdc_cmd[5] = p->linecoding.parity;
      p->cdc_cmd[6] = p->linecoding.data;
      usbd_ctrl_send(pudev, p->cdc_cmd, MIN(setup->wLength, 7));
      break;
    case SET_CONTROL_LINE_STATE:
      /* dtr/rts are not wired to anything; the core sends the status stage */
      break;
    default:
      usbd_ctrl_unsupport(pudev);
      break;
  }
}

static void msc_class_request(usbd_core_type *pudev, atlink_class_type *p, usb_setup_type *setup)
{
  switch(setup->bRequest)
  {
    case MSC_REQ_GET_MAX_LUN:
      usbd_ctrl_send(pudev, (uint8_t *)&p->msc.max_lun, 1);
      break;
    case MSC_REQ_BO_RESET:
      bot_scsi_reset(pudev);
      break;
    default:
      usbd_ctrl_unsupport(pudev);
      break;
  }
}

static void ms_os_request(usbd_core_type *pudev, usb_setup_type *setup)
{
  usbd_desc_t *desc;

  switch(setup->wIndex)
  {
    case USB_WINUSB_COMPAT_ID:
      desc = atlink_get_ms_compat_id();
      break;
    case USB_WINUSB_PROPERTIES_ID:
      desc = atlink_get_ms_properties();
      break;
    default:
      usbd_ctrl_unsupport(pudev);
      return;
  }
  usbd_ctrl_send(pudev, desc->descriptor, MIN(desc->length, setup->wLength));
}

static usb_sts_type class_setup_handler(void *udev, usb_setup_type *setup)
{
  usbd_core_type *pudev = (usbd_core_type *)udev;
  atlink_class_type *p = get_pdata(udev);

  switch(setup->bmRequestType & USB_REQ_TYPE_RESERVED)
  {
    case USB_REQ_TYPE_CLASS:
      if(LBYTE(setup->wIndex) == ATLINK_CDC_CMD_INTERFACE)
      {
        cdc_class_request(pudev, p, setup);
      }
      else if(LBYTE(setup->wIndex) == ATLINK_MSC_INTERFACE)
      {
        msc_class_request(pudev, p, setup);
      }
      else
      {
        usbd_ctrl_unsupport(pudev);
      }
      break;

    case USB_REQ_TYPE_VENDOR:
      if(setup->bRequest == ATLINK_MS_VENDOR_CODE)
      {
        ms_os_request(pudev, setup);
      }
      else
      {
        usbd_ctrl_unsupport(pudev);
      }
      break;

    case USB_REQ_TYPE_STANDARD:
      switch(setup->bRequest)
      {
        case USB_STD_REQ_GET_INTERFACE:
          usbd_ctrl_send(pudev, (uint8_t *)&p->alt_setting, 1);
          break;
        case USB_STD_REQ_SET_INTERFACE:
          p->alt_setting = setup->wValue;
          break;
        case USB_STD_REQ_CLEAR_FEATURE:
          /* halt cleared on an msc endpoint: the bot state machine recovers */
          if((setup->bmRequestType & USB_REQ_RECIPIENT_MASK) == USB_REQ_RECIPIENT_ENDPOINT &&
             (LBYTE(setup->wIndex) & 0x7F) == (ATLINK_MSC_BULK_OUT_EPT & 0x7F))
          {
            bot_scsi_clear_feature(pudev, LBYTE(setup->wIndex));
          }
          break;
        case USB_STD_REQ_SET_FEATURE:
          break;
        case USB_STD_REQ_GET_DESCRIPTOR:
          /* string indices the core does not know about */
          if(HBYTE(setup->wValue) == USB_DESCIPTOR_TYPE_STRING)
          {
            usbd_desc_t *desc = atlink_get_extra_string(LBYTE(setup->wValue));
            if(desc != NULL)
            {
              usbd_ctrl_send(pudev, desc->descriptor, MIN(desc->length, setup->wLength));
              break;
            }
          }
          usbd_ctrl_unsupport(pudev);
          break;
        default:
          usbd_ctrl_unsupport(pudev);
          break;
      }
      break;

    default:
      usbd_ctrl_unsupport(pudev);
      break;
  }
  return USB_OK;
}

static usb_sts_type class_ept0_tx_handler(void *udev)
{
  (void)udev;
  return USB_OK;
}

static usb_sts_type class_ept0_rx_handler(void *udev)
{
  atlink_class_type *p = get_pdata(udev);

  if(p->cdc_req == SET_LINE_CODING)
  {
    p->cdc_req = 0;
    p->linecoding.bitrate = (uint32_t)(p->cdc_cmd[0] | (p->cdc_cmd[1] << 8) |
                                       (p->cdc_cmd[2] << 16) | ((uint32_t)p->cdc_cmd[3] << 24));
    p->linecoding.format = p->cdc_cmd[4];
    p->linecoding.parity = p->cdc_cmd[5];
    p->linecoding.data = p->cdc_cmd[6];
    p->linecoding_changed = 1;
  }
  return USB_OK;
}

static usb_sts_type class_in_handler(void *udev, uint8_t ept_num)
{
  atlink_class_type *p = get_pdata(udev);

  switch(ept_num & 0x7F)
  {
    case ATLINK_CDC_BULK_IN_EPT & 0x7F:
      p->cdc_tx_completed = 1;
      break;
    case ATLINK_DAP_BULK_IN_EPT & 0x7F:
      p->dap_tx_completed = 1;
      break;
    case ATLINK_MSC_BULK_IN_EPT & 0x7F:
      bot_scsi_datain_handler(udev, ept_num);
      break;
    default:
      break;
  }
  return USB_OK;
}

static usb_sts_type class_out_handler(void *udev, uint8_t ept_num)
{
  usbd_core_type *pudev = (usbd_core_type *)udev;
  atlink_class_type *p = get_pdata(udev);

  switch(ept_num & 0x7F)
  {
    case ATLINK_CDC_BULK_OUT_EPT:
      p->cdc_rx_len = (uint16_t)usbd_get_recv_len(pudev, ept_num);
      p->cdc_rx_ready = 1;
      break;
    case ATLINK_DAP_BULK_OUT_EPT:
      /* DAP_TransferAbort has no response and must reach free-dap while the
         main loop may still be inside the transfer it aborts: handle it here
         and keep the endpoint receiving */
      if(dap_filter_request(p->dap_rx_buff) == false)
      {
        usbd_ept_recv(pudev, ATLINK_DAP_BULK_OUT_EPT, p->dap_rx_buff, ATLINK_DAP_MAXPACKET_SIZE);
        break;
      }
      p->dap_rx_len = (uint16_t)usbd_get_recv_len(pudev, ept_num);
      p->dap_rx_ready = 1;
      break;
    case ATLINK_MSC_BULK_OUT_EPT:
      bot_scsi_dataout_handler(udev, ept_num);
      break;
    default:
      break;
  }
  return USB_OK;
}

static usb_sts_type class_sof_handler(void *udev)
{
  (void)udev;
  return USB_OK;
}

static usb_sts_type class_event_handler(void *udev, usbd_event_type event)
{
  (void)udev;
  (void)event;
  return USB_OK;
}

uint16_t atlink_cdc_get_rxdata(usbd_core_type *udev, uint8_t *buf)
{
  atlink_class_type *p = get_pdata(udev);
  uint16_t i, len;

  if(p->cdc_rx_ready == 0)
  {
    return 0;
  }
  len = p->cdc_rx_len;
  for(i = 0; i < len; i++)
  {
    buf[i] = p->cdc_rx_buff[i];
  }
  p->cdc_rx_ready = 0;
  usbd_ept_recv(udev, ATLINK_CDC_BULK_OUT_EPT, p->cdc_rx_buff, ATLINK_CDC_MAXPACKET_SIZE);
  return len;
}

uint8_t atlink_cdc_tx_idle(usbd_core_type *udev)
{
  return get_pdata(udev)->cdc_tx_completed;
}

error_status atlink_cdc_send_data(usbd_core_type *udev, uint8_t *buf, uint16_t len)
{
  atlink_class_type *p = get_pdata(udev);

  if(p->cdc_tx_completed == 0)
  {
    return ERROR;
  }
  p->cdc_tx_completed = 0;
  usbd_ept_send(udev, ATLINK_CDC_BULK_IN_EPT, buf, len);
  return SUCCESS;
}

uint8_t atlink_cdc_get_linecoding(usbd_core_type *udev, linecoding_type *lc)
{
  atlink_class_type *p = get_pdata(udev);

  if(p->linecoding_changed == 0)
  {
    return 0;
  }
  p->linecoding_changed = 0;
  *lc = p->linecoding;
  return 1;
}

uint16_t atlink_dap_get_request(usbd_core_type *udev, uint8_t *buf)
{
  atlink_class_type *p = get_pdata(udev);
  uint16_t i, len;

  if(p->dap_rx_ready == 0)
  {
    return 0;
  }
  len = p->dap_rx_len;
  for(i = 0; i < len; i++)
  {
    buf[i] = p->dap_rx_buff[i];
  }
  p->dap_rx_ready = 0;
  usbd_ept_recv(udev, ATLINK_DAP_BULK_OUT_EPT, p->dap_rx_buff, ATLINK_DAP_MAXPACKET_SIZE);
  return len;
}

uint8_t atlink_dap_tx_idle(usbd_core_type *udev)
{
  return get_pdata(udev)->dap_tx_completed;
}

error_status atlink_dap_send_response(usbd_core_type *udev, uint8_t *buf, uint16_t len)
{
  atlink_class_type *p = get_pdata(udev);

  if(p->dap_tx_completed == 0)
  {
    return ERROR;
  }
  p->dap_tx_completed = 0;
  usbd_ept_send(udev, ATLINK_DAP_BULK_IN_EPT, buf, len);
  return SUCCESS;
}
