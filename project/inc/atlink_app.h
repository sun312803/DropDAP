/**
  **************************************************************************
  * @file     atlink_app.h
  * @brief    DropDAP application: cmsis-dap request loop and usart1 <-> usb cdc bridge
  **************************************************************************
  */

#ifndef __ATLINK_APP_H
#define __ATLINK_APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usbd_core.h"

void atlink_app_init(void);
void atlink_app_task(usbd_core_type *udev);

#ifdef __cplusplus
}
#endif

#endif
