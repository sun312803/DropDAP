/**
  **************************************************************************
  * @file     atlink_storage.h
  * @brief    offline image storage: fat volume on the w25q128, shared with the
  *           host through the msc interface
  **************************************************************************
  */

#ifndef __ATLINK_STORAGE_H
#define __ATLINK_STORAGE_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include "ff.h"

#define ATLINK_LIB_DRIVE                 "1:"

/* before usbd_connect(): probe the flash, format it on first boot or when
   KEY1 is held while powering up. the algorithm library survives that. */
void atlink_storage_init(void);

/* wipe the drive: fat with 4 kB clusters aligned to the flash sectors,
   label DROPDAP, README.TXT. the host must not have the drive mounted. */
int atlink_storage_format(void);

/* bytes of the flash the host sees as its drive. a drive formatted by older
   firmware covers the whole chip and keeps doing so until it is re-formatted;
   there is no algorithm library in that case. */
uint32_t atlink_storage_disk_size(void);

/* 1 if the hidden algorithm library is mounted as ATLINK_LIB_DRIVE */
int atlink_storage_has_lib(void);

/* jedec id read at init, 0 if no flash answered */
uint32_t atlink_storage_flash_id(void);

/* (re)mount before every offline run: the host may have changed the volume
   behind fatfs' back, so nothing cached from an earlier mount is trusted */
FRESULT atlink_storage_mount(void);
void atlink_storage_unmount(void);

#ifdef __cplusplus
}
#endif

#endif
