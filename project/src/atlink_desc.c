/**
  **************************************************************************
  * @file     atlink_desc.c
  * @brief    usb descriptors of the DropDAP composite device (cdc + cmsis-dap v2 + msc)
  *           parts are based on the usb examples in the artery bsp, which is
  *           copyright (c) artery technology and under its own terms.
  **************************************************************************
  */

#include "usb_std.h"
#include "usbd_sdr.h"
#include "usbd_core.h"
#include "atlink_desc.h"

#if (USBD_SUPPORT_WINUSB != 1)
#error "atlink needs USBD_SUPPORT_WINUSB = 1 in usb_conf.h"
#endif

#define ATLINK_CONFIG_DESC_SIZE          121
#define ATLINK_SIZ_STRING_LANGID         4

#define MCU_ID1                          (0x1FFFF7E8)
#define MCU_ID2                          (0x1FFFF7EC)
#define MCU_ID3                          (0x1FFFF7F0)

/* cmsis-dap v2 device interface guid, the one the cmsis-dap spec suggests */
#define ATLINK_DAP_GUID                  "{CDB3B5AD-293B-4663-AA36-1AAE46463776}"

static usbd_desc_t *get_device_descriptor(void);
static usbd_desc_t *get_device_qualifier(void);
static usbd_desc_t *get_device_configuration(void);
static usbd_desc_t *get_device_other_speed(void);
static usbd_desc_t *get_device_lang_id(void);
static usbd_desc_t *get_device_manufacturer_string(void);
static usbd_desc_t *get_device_product_string(void);
static usbd_desc_t *get_device_serial_string(void);
static usbd_desc_t *get_device_interface_string(void);
static usbd_desc_t *get_device_config_string(void);
static usbd_desc_t *get_device_ms_os_string(void);

/* 24 hex digits of the chip uid, also reported by DAP_Info */
char atlink_serial_number[25];

ALIGNED_HEAD static uint8_t g_desc_buffer[256] ALIGNED_TAIL;
static usbd_desc_t vp_desc;

usbd_desc_handler atlink_desc_handler =
{
  get_device_descriptor,
  get_device_qualifier,
  get_device_configuration,
  get_device_other_speed,
  get_device_lang_id,
  get_device_manufacturer_string,
  get_device_product_string,
  get_device_serial_string,
  get_device_interface_string,
  get_device_config_string,
  get_device_ms_os_string,
  atlink_get_ms_compat_id,
  atlink_get_ms_properties,
};

ALIGNED_HEAD static uint8_t g_device_desc[USB_DEVICE_DESC_LEN] ALIGNED_TAIL =
{
  USB_DEVICE_DESC_LEN,                   /* bLength */
  USB_DESCIPTOR_TYPE_DEVICE,             /* bDescriptorType */
  0x00, 0x02,                            /* bcdUSB 2.00 */
  0xEF,                                  /* bDeviceClass: miscellaneous */
  0x02,                                  /* bDeviceSubClass: common class */
  0x01,                                  /* bDeviceProtocol: interface association */
  USB_MAX_EP0_SIZE,                      /* bMaxPacketSize */
  LBYTE(ATLINK_VENDOR_ID), HBYTE(ATLINK_VENDOR_ID),
  LBYTE(ATLINK_PRODUCT_ID), HBYTE(ATLINK_PRODUCT_ID),
  LBYTE(ATLINK_BCD_DEVICE), HBYTE(ATLINK_BCD_DEVICE),
  USB_MFC_STRING,                        /* iManufacturer */
  USB_PRODUCT_STRING,                    /* iProduct */
  USB_SERIAL_STRING,                     /* iSerialNumber */
  1                                      /* bNumConfigurations */
};

ALIGNED_HEAD static uint8_t g_config_desc[ATLINK_CONFIG_DESC_SIZE] ALIGNED_TAIL =
{
  USB_DEVICE_CFG_DESC_LEN,               /* bLength */
  USB_DESCIPTOR_TYPE_CONFIGURATION,      /* bDescriptorType */
  LBYTE(ATLINK_CONFIG_DESC_SIZE), HBYTE(ATLINK_CONFIG_DESC_SIZE),
  ATLINK_NUM_INTERFACES,                 /* bNumInterfaces */
  0x01,                                  /* bConfigurationValue */
  0x00,                                  /* iConfiguration */
  0x80,                                  /* bmAttributes: bus powered */
  0xFA,                                  /* bMaxPower: 500 mA */

  /* ---- cdc: interface association ---- */
  0x08,                                  /* bLength */
  0x0B,                                  /* bDescriptorType: interface association */
  ATLINK_CDC_CMD_INTERFACE,              /* bFirstInterface */
  0x02,                                  /* bInterfaceCount */
  USB_CLASS_CODE_CDC,                    /* bFunctionClass */
  0x02,                                  /* bFunctionSubClass: acm */
  0x01,                                  /* bFunctionProtocol: at commands */
  ATLINK_STR_CDC,                        /* iFunction */

  /* ---- cdc: communication interface ---- */
  USB_DEVICE_IF_DESC_LEN,
  USB_DESCIPTOR_TYPE_INTERFACE,
  ATLINK_CDC_CMD_INTERFACE,              /* bInterfaceNumber */
  0x00,                                  /* bAlternateSetting */
  0x01,                                  /* bNumEndpoints */
  USB_CLASS_CODE_CDC,                    /* bInterfaceClass */
  0x02,                                  /* bInterfaceSubClass: acm */
  0x01,                                  /* bInterfaceProtocol */
  ATLINK_STR_CDC,                        /* iInterface */

  0x05, USBD_CDC_CS_INTERFACE, USBD_CDC_SUBTYPE_HEADER, 0x10, 0x01,     /* header, cdc 1.10 */
  0x05, USBD_CDC_CS_INTERFACE, USBD_CDC_SUBTYPE_CMF, 0x00,
        ATLINK_CDC_DATA_INTERFACE,                                      /* call management */
  0x04, USBD_CDC_CS_INTERFACE, USBD_CDC_SUBTYPE_ACM, 0x02,              /* acm: line coding */
  0x05, USBD_CDC_CS_INTERFACE, USBD_CDC_SUBTYPE_UFD,
        ATLINK_CDC_CMD_INTERFACE, ATLINK_CDC_DATA_INTERFACE,            /* union */

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_CDC_INT_EPT,
  USB_EPT_DESC_INTERRUPT,
  LBYTE(ATLINK_CDC_CMD_MAXPACKET_SIZE), HBYTE(ATLINK_CDC_CMD_MAXPACKET_SIZE),
  0xFF,                                  /* bInterval */

  /* ---- cdc: data interface ---- */
  USB_DEVICE_IF_DESC_LEN,
  USB_DESCIPTOR_TYPE_INTERFACE,
  ATLINK_CDC_DATA_INTERFACE,
  0x00,
  0x02,
  USB_CLASS_CODE_CDCDATA,
  0x00,
  0x00,
  0x00,

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_CDC_BULK_IN_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_CDC_MAXPACKET_SIZE), HBYTE(ATLINK_CDC_MAXPACKET_SIZE),
  0x00,

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_CDC_BULK_OUT_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_CDC_MAXPACKET_SIZE), HBYTE(ATLINK_CDC_MAXPACKET_SIZE),
  0x00,

  /* ---- cmsis-dap v2: vendor interface, out endpoint first as the spec asks ---- */
  USB_DEVICE_IF_DESC_LEN,
  USB_DESCIPTOR_TYPE_INTERFACE,
  ATLINK_DAP_INTERFACE,
  0x00,
  0x02,
  0xFF,                                  /* bInterfaceClass: vendor specific */
  0x00,
  0x00,
  USB_INTERFACE_STRING,                  /* iInterface: "... CMSIS-DAP ..." */

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_DAP_BULK_OUT_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_DAP_MAXPACKET_SIZE), HBYTE(ATLINK_DAP_MAXPACKET_SIZE),
  0x00,

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_DAP_BULK_IN_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_DAP_MAXPACKET_SIZE), HBYTE(ATLINK_DAP_MAXPACKET_SIZE),
  0x00,

  /* ---- mass storage: scsi transparent, bulk-only ---- */
  USB_DEVICE_IF_DESC_LEN,
  USB_DESCIPTOR_TYPE_INTERFACE,
  ATLINK_MSC_INTERFACE,
  0x00,
  0x02,
  0x08,                                  /* bInterfaceClass: mass storage */
  0x06,                                  /* bInterfaceSubClass: scsi transparent */
  0x50,                                  /* bInterfaceProtocol: bulk-only */
  ATLINK_STR_MSC,                        /* iInterface */

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_MSC_BULK_IN_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_MSC_MAXPACKET_SIZE), HBYTE(ATLINK_MSC_MAXPACKET_SIZE),
  0x00,

  USB_DEVICE_EPT_LEN,
  USB_DESCIPTOR_TYPE_ENDPOINT,
  ATLINK_MSC_BULK_OUT_EPT,
  USB_EPT_DESC_BULK,
  LBYTE(ATLINK_MSC_MAXPACKET_SIZE), HBYTE(ATLINK_MSC_MAXPACKET_SIZE),
  0x00,
};

ALIGNED_HEAD static uint8_t g_string_lang_id[ATLINK_SIZ_STRING_LANGID] ALIGNED_TAIL =
{
  ATLINK_SIZ_STRING_LANGID,
  USB_DESCIPTOR_TYPE_STRING,
  0x09,
  0x04,
};

/* "MSFT100" + vendor code: tells windows to ask for the os descriptors below */
ALIGNED_HEAD static uint8_t g_ms_os_string[18] ALIGNED_TAIL =
{
  18,
  USB_DESCIPTOR_TYPE_STRING,
  'M', 0, 'S', 0, 'F', 0, 'T', 0, '1', 0, '0', 0, '0', 0,
  ATLINK_MS_VENDOR_CODE,
  0x00,
};

/* extended compat id: interface 2 binds to winusb, cdc keeps usbser */
ALIGNED_HEAD static uint8_t g_ms_compat_id[40] ALIGNED_TAIL =
{
  40, 0, 0, 0,                           /* dwLength */
  0x00, 0x01,                            /* bcdVersion 1.00 */
  0x04, 0x00,                            /* wIndex: extended compat id */
  1,                                     /* bCount */
  0, 0, 0, 0, 0, 0, 0,                   /* reserved */
  ATLINK_DAP_INTERFACE,                  /* bFirstInterfaceNumber */
  1,                                     /* reserved */
  'W', 'I', 'N', 'U', 'S', 'B', 0, 0,    /* compatibleID */
  0, 0, 0, 0, 0, 0, 0, 0,                /* subCompatibleID */
  0, 0, 0, 0, 0, 0,                      /* reserved */
};

/* extended properties: DeviceInterfaceGUIDs, filled in at runtime (utf-16) */
#define MS_PROP_NAME                     "DeviceInterfaceGUIDs"
#define MS_PROP_NAME_LEN                 ((sizeof(MS_PROP_NAME)) * 2)                /* incl. nul */
#define MS_PROP_DATA_LEN                 ((sizeof(ATLINK_DAP_GUID) + 1) * 2)         /* multi_sz: 2 nuls */
#define MS_PROP_SECTION_LEN              (4 + 4 + 2 + MS_PROP_NAME_LEN + 4 + MS_PROP_DATA_LEN)
#define MS_PROP_DESC_LEN                 (10 + MS_PROP_SECTION_LEN)

ALIGNED_HEAD static uint8_t g_ms_properties[MS_PROP_DESC_LEN] ALIGNED_TAIL;

static usbd_desc_t device_descriptor = { USB_DEVICE_DESC_LEN, g_device_desc };
static usbd_desc_t config_descriptor = { ATLINK_CONFIG_DESC_SIZE, g_config_desc };
static usbd_desc_t langid_descriptor = { ATLINK_SIZ_STRING_LANGID, g_string_lang_id };
static usbd_desc_t ms_os_string_descriptor = { sizeof(g_ms_os_string), g_ms_os_string };
static usbd_desc_t ms_compat_id_descriptor = { sizeof(g_ms_compat_id), g_ms_compat_id };
static usbd_desc_t ms_properties_descriptor = { MS_PROP_DESC_LEN, g_ms_properties };

static uint16_t usbd_unicode_convert(const char *string, uint8_t *unicode_buf)
{
  uint16_t str_len = 0, id_pos = 2;

  while(*string != '\0')
  {
    str_len ++;
    unicode_buf[id_pos ++] = (uint8_t)*string ++;
    unicode_buf[id_pos ++] = 0x00;
  }
  str_len = str_len * 2 + 2;
  unicode_buf[0] = (uint8_t)str_len;
  unicode_buf[1] = USB_DESCIPTOR_TYPE_STRING;
  return str_len;
}

static usbd_desc_t *string_desc(const char *string)
{
  vp_desc.length = usbd_unicode_convert(string, g_desc_buffer);
  vp_desc.descriptor = g_desc_buffer;
  return &vp_desc;
}

static void hex_to_ascii(uint32_t value, char *out)
{
  static const char hex[] = "0123456789ABCDEF";
  int i;

  for(i = 7; i >= 0; i--)
  {
    out[i] = hex[value & 0xF];
    value >>= 4;
  }
}

static void put_le16(uint8_t *p, uint16_t v)
{
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
  put_le16(p, (uint16_t)v);
  put_le16(p + 2, (uint16_t)(v >> 16));
}

static uint8_t *put_utf16(uint8_t *p, const char *s)
{
  do
  {
    *p++ = (uint8_t)*s;
    *p++ = 0;
  } while(*s++ != '\0');
  return p;
}

static void build_ms_properties(void)
{
  uint8_t *p = g_ms_properties;

  put_le32(p, MS_PROP_DESC_LEN);         /* dwLength */
  put_le16(p + 4, 0x0100);               /* bcdVersion */
  put_le16(p + 6, 0x0005);               /* wIndex: extended properties */
  put_le16(p + 8, 1);                    /* wCount */
  p += 10;

  put_le32(p, MS_PROP_SECTION_LEN);      /* dwSize */
  put_le32(p + 4, 7);                    /* dwPropertyDataType: REG_MULTI_SZ */
  put_le16(p + 8, MS_PROP_NAME_LEN);     /* wPropertyNameLength */
  p = put_utf16(p + 10, MS_PROP_NAME);
  put_le32(p, MS_PROP_DATA_LEN);         /* dwPropertyDataLength */
  p = put_utf16(p + 4, ATLINK_DAP_GUID);
  *p++ = 0;                              /* multi_sz terminator */
  *p++ = 0;
}

/**
  * @brief  build the runtime parts: uid serial number and ms properties
  * @param  none
  * @retval none
  */
static void atlink_desc_prepare(void)
{
  static uint8_t prepared = 0;

  if(prepared)
  {
    return;
  }
  prepared = 1;

  hex_to_ascii(*(uint32_t *)MCU_ID1, &atlink_serial_number[0]);
  hex_to_ascii(*(uint32_t *)MCU_ID2, &atlink_serial_number[8]);
  hex_to_ascii(*(uint32_t *)MCU_ID3, &atlink_serial_number[16]);
  atlink_serial_number[24] = '\0';

  build_ms_properties();
}

static usbd_desc_t *get_device_descriptor(void)
{
  atlink_desc_prepare();
  return &device_descriptor;
}

static usbd_desc_t *get_device_qualifier(void)
{
  return NULL;
}

static usbd_desc_t *get_device_configuration(void)
{
  return &config_descriptor;
}

static usbd_desc_t *get_device_other_speed(void)
{
  return NULL;
}

static usbd_desc_t *get_device_lang_id(void)
{
  return &langid_descriptor;
}

static usbd_desc_t *get_device_manufacturer_string(void)
{
  return string_desc(ATLINK_MANUFACTURER_STRING);
}

static usbd_desc_t *get_device_product_string(void)
{
  return string_desc(ATLINK_PRODUCT_STRING);
}

static usbd_desc_t *get_device_serial_string(void)
{
  atlink_desc_prepare();
  return string_desc(atlink_serial_number);
}

static usbd_desc_t *get_device_interface_string(void)
{
  return string_desc(ATLINK_DAP_INTERFACE_STRING);
}

static usbd_desc_t *get_device_config_string(void)
{
  return string_desc(ATLINK_CONFIGURATION_STRING);
}

static usbd_desc_t *get_device_ms_os_string(void)
{
  return &ms_os_string_descriptor;
}

usbd_desc_t *atlink_get_extra_string(uint8_t index)
{
  switch(index)
  {
    case ATLINK_STR_CDC:
      return string_desc(ATLINK_CDC_FUNCTION_STRING);
    case ATLINK_STR_MSC:
      return string_desc(ATLINK_MSC_INTERFACE_STRING);
    default:
      return NULL;
  }
}

usbd_desc_t *atlink_get_ms_compat_id(void)
{
  return &ms_compat_id_descriptor;
}

usbd_desc_t *atlink_get_ms_properties(void)
{
  atlink_desc_prepare();
  return &ms_properties_descriptor;
}
