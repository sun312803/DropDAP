/**
  **************************************************************************
  * @file     atlink_flm.c
  * @brief    cmsis flash algorithm (.FLM, elf32) parsing and loading.
  *
  *           an FLM is a position independent elf: PrgCode and PrgData are
  *           linked from address 0, FlashDevice (section DevDscr) describes
  *           the flash, and the entry points are plain symbols.
  **************************************************************************
  */

#include <string.h>
#include "atlink_flm.h"
#include "atlink_swd.h"

#define SHT_PROGBITS                     1
#define SHT_SYMTAB                       2
#define SHT_NOBITS                       8
#define SHF_ALLOC                        0x2

#define MAX_SECTIONS                     64
#define SHSTRTAB_MAX                     512

typedef struct
{
  uint32_t name, type, flags, addr, offset, size, link;
} shdr_type;

static int read_at(FIL *f, uint32_t off, void *buf, uint32_t len)
{
  UINT br;

  if(f_lseek(f, off) != FR_OK || f_read(f, buf, len, &br) != FR_OK || br != len)
  {
    return -1;
  }
  return 0;
}

static uint32_t le32(const uint8_t *p)
{
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t le16(const uint8_t *p)
{
  return (uint16_t)(p[0] | (p[1] << 8));
}

static int read_shdr(FIL *f, uint32_t shoff, uint32_t entsize, uint32_t idx, shdr_type *sh)
{
  uint8_t b[28];

  if(read_at(f, shoff + idx * entsize, b, sizeof(b)) != 0)
  {
    return -1;
  }
  sh->name = le32(b + 0);
  sh->type = le32(b + 4);
  sh->flags = le32(b + 8);
  sh->addr = le32(b + 12);
  sh->offset = le32(b + 16);
  sh->size = le32(b + 20);
  sh->link = le32(b + 24);
  return 0;
}

/* compare a nul-terminated string stored in the file with s */
static int name_is(FIL *f, uint32_t off, const char *s)
{
  char buf[16];
  uint32_t n = strlen(s) + 1;

  if(n > sizeof(buf) || read_at(f, off, buf, n) != 0)
  {
    return 0;
  }
  return memcmp(buf, s, n) == 0;
}

static int parse_flash_device(FIL *f, uint32_t off, flm_type *flm)
{
  uint8_t b[160];
  uint8_t run[8];
  uint32_t i;

  if(read_at(f, off, b, sizeof(b)) != 0)
  {
    return -1;
  }
  memcpy(flm->dev_name, b + 2, sizeof(flm->dev_name) - 1);
  flm->dev_name[sizeof(flm->dev_name) - 1] = '\0';
  flm->dev_addr = le32(b + 132);
  flm->dev_size = le32(b + 136);
  flm->page_size = le32(b + 140);
  flm->empty = b[148];
  flm->to_prog = le32(b + 152);
  flm->to_erase = le32(b + 156);

  /* sector runs, terminated by 0xffffffff / 0xffffffff */
  for(i = 0; i < FLM_MAX_SECTOR_RUNS; i++)
  {
    if(read_at(f, off + 160 + i * 8, run, 8) != 0)
    {
      return -1;
    }
    if(le32(run) == 0xFFFFFFFF)
    {
      break;
    }
    flm->runs[i].size = le32(run);
    flm->runs[i].addr = le32(run + 4);
  }
  flm->n_runs = i;

  if(flm->n_runs == 0 || flm->page_size == 0 || flm->dev_size == 0)
  {
    return -1;
  }
  return 0;
}

int flm_read_name(FIL *f, char *name, uint32_t size)
{
  uint8_t eh[52];
  uint32_t shoff, entsize, shnum, i;
  shdr_type sh, shs;

  if(read_at(f, 0, eh, sizeof(eh)) != 0 || memcmp(eh, "\x7F" "ELF", 4) != 0 ||
     eh[4] != 1 || eh[5] != 1)
  {
    return -1;
  }
  shoff = le32(eh + 0x20);
  entsize = le16(eh + 0x2E);
  shnum = le16(eh + 0x30);
  if(shnum > MAX_SECTIONS || entsize < 40 ||
     read_shdr(f, shoff, entsize, le16(eh + 0x32), &shs) != 0)
  {
    return -1;
  }
  for(i = 0; i < shnum; i++)
  {
    if(read_shdr(f, shoff, entsize, i, &sh) != 0)
    {
      return -1;
    }
    if(sh.type == SHT_PROGBITS && name_is(f, shs.offset + sh.name, "DevDscr"))
    {
      if(read_at(f, sh.offset + 2, name, size - 1) != 0)
      {
        return -1;
      }
      name[size - 1] = '\0';
      return 0;
    }
  }
  return -1;
}

int flm_parse(FIL *f, flm_type *flm)
{
  static char shstr[SHSTRTAB_MAX];
  uint8_t eh[52];
  uint32_t shoff, entsize, shnum, shstrndx, i;
  shdr_type sh, shs, symtab, strtab;
  int have_symtab = 0, have_code = 0, have_data = 0;
  uint32_t flash_device_sym = FLM_NO_FUNC, flash_device_shndx = 0;

  memset(flm, 0, sizeof(*flm));
  flm->init = flm->uninit = flm->erase_chip = flm->erase_sector = flm->program_page = FLM_NO_FUNC;

  if(read_at(f, 0, eh, sizeof(eh)) != 0 || memcmp(eh, "\x7F" "ELF", 4) != 0 ||
     eh[4] != 1 /* 32-bit */ || eh[5] != 1 /* little endian */)
  {
    return -1;
  }
  shoff = le32(eh + 0x20);
  entsize = le16(eh + 0x2E);
  shnum = le16(eh + 0x30);
  shstrndx = le16(eh + 0x32);
  if(shnum == 0 || shnum > MAX_SECTIONS || shstrndx >= shnum || entsize < 40)
  {
    return -1;
  }

  if(read_shdr(f, shoff, entsize, shstrndx, &shs) != 0)
  {
    return -1;
  }
  memset(shstr, 0, sizeof(shstr));
  if(read_at(f, shs.offset, shstr, shs.size < SHSTRTAB_MAX - 1 ? shs.size : SHSTRTAB_MAX - 1) != 0)
  {
    return -1;
  }

  for(i = 0; i < shnum; i++)
  {
    const char *name;

    if(read_shdr(f, shoff, entsize, i, &sh) != 0)
    {
      return -1;
    }
    name = (sh.name < SHSTRTAB_MAX) ? &shstr[sh.name] : "";

    if(sh.type == SHT_SYMTAB && !have_symtab)
    {
      symtab = sh;
      have_symtab = 1;
    }
    else if((sh.flags & SHF_ALLOC) && (strcmp(name, "PrgCode") == 0 || strcmp(name, "PrgData") == 0))
    {
      if(flm->n_load >= FLM_MAX_LOAD_SECTIONS)
      {
        return -1;
      }
      flm->load[flm->n_load].addr = sh.addr;
      flm->load[flm->n_load].offset = sh.offset;
      flm->load[flm->n_load].size = sh.size;
      flm->load[flm->n_load].nobits = (sh.type == SHT_NOBITS);
      flm->n_load++;

      if(sh.addr + sh.size > flm->image_size)
      {
        flm->image_size = sh.addr + sh.size;
      }
      if(name[3] == 'C')
      {
        have_code = 1;
      }
      else if(!have_data)
      {
        flm->static_base = sh.addr;
        have_data = 1;
      }
    }
  }
  if(!have_symtab || !have_code)
  {
    return -1;
  }
  if(!have_data)
  {
    flm->static_base = flm->image_size;
  }
  if(read_shdr(f, shoff, entsize, symtab.link, &strtab) != 0)
  {
    return -1;
  }

  /* symbols: the entry points and the FlashDevice descriptor */
  for(i = 0; i < symtab.size / 16; i++)
  {
    uint8_t s[16];
    uint32_t name_off, value;

    if(read_at(f, symtab.offset + i * 16, s, sizeof(s)) != 0)
    {
      return -1;
    }
    name_off = strtab.offset + le32(s);
    value = le32(s + 4);

    if(le32(s) == 0)
    {
      continue;
    }
    if(name_is(f, name_off, "Init"))
      flm->init = value;
    else if(name_is(f, name_off, "UnInit"))
      flm->uninit = value;
    else if(name_is(f, name_off, "EraseChip"))
      flm->erase_chip = value;
    else if(name_is(f, name_off, "EraseSector"))
      flm->erase_sector = value;
    else if(name_is(f, name_off, "ProgramPage"))
      flm->program_page = value;
    else if(name_is(f, name_off, "FlashDevice"))
    {
      flash_device_sym = value;
      flash_device_shndx = le16(s + 14);
    }
  }

  if(flm->init == FLM_NO_FUNC || flm->program_page == FLM_NO_FUNC ||
     (flm->erase_sector == FLM_NO_FUNC && flm->erase_chip == FLM_NO_FUNC) ||
     flash_device_sym == FLM_NO_FUNC || flash_device_shndx >= shnum)
  {
    return -1;
  }

  /* FlashDevice: file offset = section offset + (symbol - section address) */
  if(read_shdr(f, shoff, entsize, flash_device_shndx, &sh) != 0)
  {
    return -1;
  }
  return parse_flash_device(f, sh.offset + (flash_device_sym - sh.addr), flm);
}

int flm_load(FIL *f, const flm_type *flm, uint32_t base)
{
  uint8_t buf[256];
  uint32_t i, done;

  for(i = 0; i < flm->n_load; i++)
  {
    uint32_t size = (flm->load[i].size + 3) & ~3UL;

    for(done = 0; done < size; done += sizeof(buf))
    {
      uint32_t n = size - done;

      if(n > sizeof(buf))
      {
        n = sizeof(buf);
      }
      memset(buf, 0, sizeof(buf));
      if(!flm->load[i].nobits)
      {
        uint32_t avail = flm->load[i].size - done;
        if(read_at(f, flm->load[i].offset + done, buf, avail < n ? avail : n) != 0)
        {
          return -1;
        }
      }
      if(swd_mem_write(base + flm->load[i].addr + done, buf, n) != SWD_OK)
      {
        return -1;
      }
    }
  }
  return 0;
}

int flm_sector_of(const flm_type *flm, uint32_t addr, uint32_t *start, uint32_t *size)
{
  uint32_t off, i, run_end, sz;

  if(addr < flm->dev_addr || addr - flm->dev_addr >= flm->dev_size)
  {
    return -1;
  }
  off = addr - flm->dev_addr;

  for(i = 0; i < flm->n_runs; i++)
  {
    run_end = (i + 1 < flm->n_runs) ? flm->runs[i + 1].addr : flm->dev_size;
    if(off >= flm->runs[i].addr && off < run_end)
    {
      sz = flm->runs[i].size;
      *start = flm->dev_addr + flm->runs[i].addr + ((off - flm->runs[i].addr) / sz) * sz;
      *size = sz;
      return 0;
    }
  }
  return -1;
}
