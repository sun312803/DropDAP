/**
  **************************************************************************
  * @file     msc_diskio.c
  * @brief    msc disk backend: the w25q128 as one 512-byte-block lun, without
  *           the hidden algorithm library at its end.
  *           runs in the usb irq.
  **************************************************************************
  */

#include "msc_diskio.h"
#include "spi_flash.h"
#include "atlink_storage.h"
#include "atlink_msc_scsi.h"

#pragma GCC optimize ("O2")

/* [erased_start, erased_end): erased by the current WRITE command ahead of
   its own data. only valid inside that command, whose addresses increase. */
static uint32_t erased_start, erased_end;

/* scsi inquiry: removable direct-access device */
static uint8_t scsi_inquiry[36] =
{
  0x00,                                  /* peripheral device type: direct access */
  0x80,                                  /* removable */
  0x02,                                  /* version */
  0x02,                                  /* response data format */
  36 - 5,                                /* additional length */
  0x00, 0x00, 0x00,
  'D', 'r', 'o', 'p', 'D', 'A', 'P', ' ',                               /* vendor, 8 */
  'O', 'f', 'f', 'l', 'i', 'n', 'e', ' ', 'D', 'i', 's', 'k', ' ', ' ', ' ', ' ', /* product, 16 */
  '1', '.', '0', '0',                                                   /* revision, 4 */
};

uint8_t *get_inquiry(uint8_t lun)
{
  (void)lun;
  return scsi_inquiry;
}

usb_sts_type msc_disk_read(uint8_t lun, uint64_t addr, uint8_t *read_buf, uint32_t len)
{
  (void)lun;
  if(addr + len > atlink_storage_disk_size())
  {
    return USB_FAIL;
  }
  spi_flash_read((uint32_t)addr, read_buf, len);
  return USB_OK;
}

/**
  * @brief  one chunk (<= 4 kB) of a scsi WRITE command.
  *         sectors / 64 kB blocks the command overwrites completely are erased
  *         in one go without reading them first; only partial sectors take the
  *         read-modify-write path. a 64 kB block erase costs ~150 ms against
  *         16 x 45 ms for its sectors, which is what limits overwrite speed.
  */
usb_sts_type msc_disk_write(uint8_t lun, uint64_t addr, uint8_t *buf, uint32_t len)
{
  msc_type *pmsc = atlink_msc_data();
  uint32_t a = (uint32_t)addr, end = a + len, cmd_end, n;

  (void)lun;
  if(addr + len > atlink_storage_disk_size())
  {
    return USB_FAIL;
  }

  /* blk_len still includes this chunk: first chunk of a new command? */
  if(pmsc->blk_len == pmsc->cbw_struct.dCBWDataTransferLength)
  {
    erased_start = erased_end = 0;
  }
  cmd_end = a + pmsc->blk_len;

  while(a < end)
  {
    if(a >= erased_start && a < erased_end)
    {
      n = ((end < erased_end) ? end : erased_end) - a;
      spi_flash_program(a, buf, n);
    }
    else if((a & (SPI_FLASH_BLOCK_SIZE - 1)) == 0 && a + SPI_FLASH_BLOCK_SIZE <= cmd_end)
    {
      spi_flash_erase(a, SPI_FLASH_BLOCK_SIZE);
      erased_start = a;
      erased_end = a + SPI_FLASH_BLOCK_SIZE;
      continue;
    }
    else if((a & (SPI_FLASH_SECTOR_SIZE - 1)) == 0 && a + SPI_FLASH_SECTOR_SIZE <= cmd_end)
    {
      spi_flash_erase(a, SPI_FLASH_SECTOR_SIZE);
      erased_start = a;
      erased_end = a + SPI_FLASH_SECTOR_SIZE;
      continue;
    }
    else
    {
      /* partial sector: keep the bytes around it */
      uint32_t sector_end = (a | (SPI_FLASH_SECTOR_SIZE - 1)) + 1;
      n = ((end < sector_end) ? end : sector_end) - a;
      if(spi_flash_write(a, buf, n) != 0)
      {
        return USB_FAIL;
      }
    }
    a += n;
    buf += n;
  }
  return USB_OK;
}

usb_sts_type msc_disk_capacity(uint8_t lun, uint32_t *blk_nbr, uint32_t *blk_size)
{
  (void)lun;
  *blk_nbr = atlink_storage_disk_size() / MSC_DISK_BLOCK_SIZE;
  *blk_size = MSC_DISK_BLOCK_SIZE;
  return USB_OK;
}
