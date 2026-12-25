/**
  **************************************************************************
  * @file     msc_diskio.h
  * @brief    msc disk backend: the whole w25q128 as one 512-byte-block lun
  **************************************************************************
  */

#ifndef __MSC_DISKIO_H
#define __MSC_DISKIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include "usb_std.h"

#define MSC_DISK_BLOCK_SIZE              512

uint8_t *get_inquiry(uint8_t lun);
usb_sts_type msc_disk_read(uint8_t lun, uint64_t addr, uint8_t *read_buf, uint32_t len);
usb_sts_type msc_disk_write(uint8_t lun, uint64_t addr, uint8_t *buf, uint32_t len);
usb_sts_type msc_disk_capacity(uint8_t lun, uint32_t *blk_nbr, uint32_t *blk_size);

#ifdef __cplusplus
}
#endif

#endif
