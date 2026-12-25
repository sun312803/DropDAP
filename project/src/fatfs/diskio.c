/**
  **************************************************************************
  * @file     diskio.c
  * @brief    fatfs glue for the w25q128, main loop side. the same chip is the
  *           usb msc disk, so every access holds spi_flash_lock().
  *           drive 0 is the usb disk, drive 1 the hidden algorithm library.
  **************************************************************************
  */

#include "ff.h"
#include "diskio.h"
#include "spi_flash.h"
#include "atlink_storage.h"

#define SECTOR_SIZE                      512
#define DRIVES                           2

static uint32_t drive_base(BYTE pdrv)
{
  return (pdrv == 0) ? 0 : SPI_FLASH_LIB_ADDR;
}

static uint32_t drive_sectors(BYTE pdrv)
{
  return ((pdrv == 0) ? atlink_storage_disk_size() : SPI_FLASH_LIB_SIZE) / SECTOR_SIZE;
}

/* a damaged volume must not reach into the other drive */
static int bad_range(BYTE pdrv, LBA_t sector, UINT count)
{
  return pdrv >= DRIVES || count > drive_sectors(pdrv) || sector > drive_sectors(pdrv) - count;
}

DSTATUS disk_status(BYTE pdrv)
{
  return (pdrv < DRIVES) ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
  /* spi_flash_init() runs once at boot in atlink_storage_init() */
  return disk_status(pdrv);
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
  if(bad_range(pdrv, sector, count))
  {
    return RES_PARERR;
  }
  spi_flash_lock();
  spi_flash_read(drive_base(pdrv) + (uint32_t)sector * SECTOR_SIZE, buff, (uint32_t)count * SECTOR_SIZE);
  spi_flash_unlock();
  return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
  int ret;

  if(bad_range(pdrv, sector, count))
  {
    return RES_PARERR;
  }
  spi_flash_lock();
  ret = spi_flash_write(drive_base(pdrv) + (uint32_t)sector * SECTOR_SIZE, buff, (uint32_t)count * SECTOR_SIZE);
  spi_flash_unlock();
  return (ret == 0) ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
  if(pdrv >= DRIVES)
  {
    return RES_PARERR;
  }

  switch(cmd)
  {
    case CTRL_SYNC:
      /* spi_flash_write() is write-through */
      return RES_OK;
    case GET_SECTOR_COUNT:
      *(LBA_t *)buff = drive_sectors(pdrv);
      return RES_OK;
    case GET_SECTOR_SIZE:
      *(WORD *)buff = SECTOR_SIZE;
      return RES_OK;
    case GET_BLOCK_SIZE:
      /* erase block in sectors: lets f_mkfs align the data area to 4k */
      *(DWORD *)buff = SPI_FLASH_SECTOR_SIZE / SECTOR_SIZE;
      return RES_OK;
    default:
      return RES_PARERR;
  }
}
