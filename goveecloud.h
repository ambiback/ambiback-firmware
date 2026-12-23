#ifndef goveecloud_h
#define goveecloud_h

/* Names and number of segments of the lights from the Govee Developer API
     GET https://openapi.api.govee.com/router/api/v1/user/devices, header Govee-API-Key
   The LAN API reports only model and id. Optional: without a key of the user nothing is sent
   to Govee, and the colors always go over the LAN.
   No Arduino dependencies, host test: tests/govee_test.cpp */

#include "goveeprotocol.h"
#include "jsonreader.h"

#define GOVEE_CLOUD_HOST "openapi.api.govee.com"
#define GOVEE_CLOUD_PATH "/router/api/v1/user/devices"
#define GOVEE_KEY_MIN 16
#define GOVEE_KEY_MAX 65         /* with the final 0, keys known so far have 36 characters */
#define GOVEE_CLOUD_DEVICES 16

struct GoveeCloudDevice {
  char id[GOVEE_ID_MAX];
  char sku[GOVEE_SKU_MAX];
  char name[GOVEE_NAME_MAX];     /* name in the Govee Home app */
  uint8_t segments;              /* 0 = unknown or one color only */
};

struct GoveeCloudList {
  int count;
  GoveeCloudDevice device[GOVEE_CLOUD_DEVICES];
};

/* The key goes into a header line: nothing that could end the line */
inline bool goveeKeyValid(const char* psz) {
  const size_t n = strlen(psz);
  if (n < GOVEE_KEY_MIN || n >= GOVEE_KEY_MAX) return false;
  for (size_t i = 0; i < n; i++) {
    const char c = psz[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_')) return false;
  }
  return true;
}

/* Same id, with or without separators, upper or lower case */
inline bool goveeSameId(const char* a, const char* b) {
  if (!*a || !*b) return false;
  while (true) {
    while (*a == ':' || *a == '-') a++;
    while (*b == ':' || *b == '-') b++;
    const char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
    const char y = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
    if (x != y) return false;
    if (!x) return true;
    a++;
    b++;
  }
}

inline const GoveeCloudDevice* goveeCloudFind(const GoveeCloudList* pList, const char* pszId) {
  for (int i = 0; pList != NULL && i < pList->count; i++)
    if (goveeSameId(pList->device[i].id, pszId)) return &pList->device[i];
  return NULL;
}

/* A first layout for a new light: the segments spread like goveeDefaults does (5, 3, 5, 3) */
inline void goveeSuggestLayout(int iSegments, LampLayout* p) {
  if (iSegments < 1 || iSegments > GOVEE_MAX_SEGMENTS) return;
  const int iSide = iSegments * 3 / 16;
  const int iRest = iSegments - 2 * iSide;
  p->side[LAMP_LEFT] = p->side[LAMP_RIGHT] = (uint8_t)iSide;
  p->side[LAMP_BOTTOM] = (uint8_t)(iRest / 2);
  p->side[LAMP_TOP] = (uint8_t)(iRest - iRest / 2);
}

/* {"code":200,"data":[{"sku":"H619A","device":"1F:80:..","deviceName":"..","capabilities":[
     {"type":"devices.capabilities.segment_color_setting","parameters":{"fields":[
       {"fieldName":"segment","elementRange":{"min":0,"max":14},"options":[{"value":0},..]}]}}]}]}
   Takes the answer byte by byte. Only devices with a color are kept: an account can also have
   plugs, sensors and heaters. */
class GoveeCloudReader : public JsonReader {
public:
  explicit GoveeCloudReader(GoveeCloudList* pList) : m_pList(pList), m_iCode(200), m_bComplete(false) {
    memset(pList, 0, sizeof(*pList));
    ResetDevice();
  }
  /* The whole answer was read and Govee reported no error */
  bool Ok() const { return m_bComplete && m_iCode == 200; }

protected:
  void OnValue(int iDepth, const char* psz) {
    if (iDepth == 1 && Key(1, "code")) m_iCode = atoi(psz);
    if (!Key(1, "data")) return;
    if (iDepth == 3) {
      if (Key(3, "device")) goveeCleanText(psz, strlen(psz), m_dev.id, sizeof(m_dev.id));
      else if (Key(3, "sku")) goveeCleanText(psz, strlen(psz), m_dev.sku, sizeof(m_dev.sku));
      else if (Key(3, "deviceName")) goveeCleanText(psz, strlen(psz), m_dev.name, sizeof(m_dev.name));
      return;
    }
    if (iDepth < 5 || !Key(3, "capabilities")) return;
    if (iDepth == 5 && Key(5, "type")) {
      m_bSegments = EndsWith(psz, ".segment_color_setting");
      m_bColor = m_bSegments || EndsWith(psz, ".color_setting");
    }
    if (iDepth < 8 || !Key(5, "parameters") || !Key(6, "fields")) return;
    if (iDepth == 8 && Key(8, "fieldName")) m_bSegmentField = (strcmp(psz, "segment") == 0);
    /* The list of allowed numbers, some answers have only a range or a size */
    if (iDepth == 10 && Key(8, "options") && Key(10, "value") && Number(psz)) {
      m_iOptions++;
      if (atoi(psz) + 1 > m_iOptions) m_iOptions = atoi(psz) + 1;
    } else if (iDepth == 9 && (Key(8, "elementRange") || Key(8, "range")) && Number(psz)) {
      if (Key(9, "min")) m_iMin = atoi(psz);
      if (Key(9, "max")) m_iMax = atoi(psz);
    } else if (iDepth == 9 && Key(8, "size") && Key(9, "max") && Number(psz)) {
      m_iSize = atoi(psz);
    }
  }

  void OnObjectEnd(int iDepth) {
    if (iDepth == 1) m_bComplete = true;
    if (!Key(1, "data")) return;
    if (iDepth == 8 && Key(3, "capabilities")) {
      if (m_bSegmentField) {
        const int n = (m_iOptions > 0 ? m_iOptions : (m_iMax >= 0 ? m_iMax - m_iMin + 1 : m_iSize));
        if (n > m_iSegments) m_iSegments = n;
      }
      ResetField();
    } else if (iDepth == 5 && Key(3, "capabilities")) {
      if (m_bColor) m_bLight = true;
      if (m_bSegments && m_iSegments >= 1 && m_iSegments <= GOVEE_MAX_SEGMENTS) m_dev.segments = (uint8_t)m_iSegments;
      ResetCapability();
    } else if (iDepth == 3) {
      if (m_bLight && m_dev.id[0] && m_pList->count < GOVEE_CLOUD_DEVICES) m_pList->device[m_pList->count++] = m_dev;
      ResetDevice();
    }
  }

private:
  static bool EndsWith(const char* psz, const char* pszEnd) {
    const size_t a = strlen(psz), b = strlen(pszEnd);
    return a >= b && strcmp(psz + a - b, pszEnd) == 0;
  }
  static bool Number(const char* psz) {
    const size_t n = strlen(psz);
    return n >= 1 && n <= 4 && strspn(psz, "0123456789") == n;
  }
  void ResetField() { m_bSegmentField = false; m_iOptions = 0; m_iMin = 0; m_iMax = -1; m_iSize = 0; }
  void ResetCapability() { m_bSegments = m_bColor = false; m_iSegments = 0; ResetField(); }
  void ResetDevice() { memset(&m_dev, 0, sizeof(m_dev)); m_bLight = false; ResetCapability(); }

  GoveeCloudList* m_pList;
  int m_iCode;
  bool m_bComplete;
  GoveeCloudDevice m_dev;
  bool m_bLight, m_bSegments, m_bColor, m_bSegmentField;
  int m_iSegments, m_iOptions, m_iMin, m_iMax, m_iSize;
};

/* Amazon Root CA 1 (until 2038-01-17), the root of the certificate of GOVEE_CLOUD_HOST.
   The API key must only go to Govee, so this connection is checked, unlike the update server.
   SHA-256 8ECDE6884F3D87B1125BA31AC3FCB13D7016DE7F57CC904FE1CB97C6AE98196E */
static const char GOVEE_CLOUD_CA[] =
  "-----BEGIN CERTIFICATE-----\n"
  "MIIDQTCCAimgAwIBAgITBmyfz5m/jAo54vB4ikPmljZbyjANBgkqhkiG9w0BAQsF\n"
  "ADA5MQswCQYDVQQGEwJVUzEPMA0GA1UEChMGQW1hem9uMRkwFwYDVQQDExBBbWF6\n"
  "b24gUm9vdCBDQSAxMB4XDTE1MDUyNjAwMDAwMFoXDTM4MDExNzAwMDAwMFowOTEL\n"
  "MAkGA1UEBhMCVVMxDzANBgNVBAoTBkFtYXpvbjEZMBcGA1UEAxMQQW1hem9uIFJv\n"
  "b3QgQ0EgMTCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoCggEBALJ4gHHKeNXj\n"
  "ca9HgFB0fW7Y14h29Jlo91ghYPl0hAEvrAIthtOgQ3pOsqTQNroBvo3bSMgHFzZM\n"
  "9O6II8c+6zf1tRn4SWiw3te5djgdYZ6k/oI2peVKVuRF4fn9tBb6dNqcmzU5L/qw\n"
  "IFAGbHrQgLKm+a/sRxmPUDgH3KKHOVj4utWp+UhnMJbulHheb4mjUcAwhmahRWa6\n"
  "VOujw5H5SNz/0egwLX0tdHA114gk957EWW67c4cX8jJGKLhD+rcdqsq08p8kDi1L\n"
  "93FcXmn/6pUCyziKrlA4b9v7LWIbxcceVOF34GfID5yHI9Y/QCB/IIDEgEw+OyQm\n"
  "jgSubJrIqg0CAwEAAaNCMEAwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMC\n"
  "AYYwHQYDVR0OBBYEFIQYzIU07LwMlJQuCFmcx7IQTgoIMA0GCSqGSIb3DQEBCwUA\n"
  "A4IBAQCY8jdaQZChGsV2USggNiMOruYou6r4lK5IpDB/G/wkjUu0yKGX9rbxenDI\n"
  "U5PMCCjjmCXPI6T53iHTfIUJrU6adTrCC2qJeHZERxhlbI1Bjjt/msv0tadQ1wUs\n"
  "N+gDS63pYaACbvXy8MWy7Vu33PqUXHeeE6V/Uq2V8viTO96LXFvKWlJbYK8U90vv\n"
  "o/ufQJVtMVT8QtPHRh8jrdkPSHCa2XV4cdFyQzR1bldZwgJcJmApzyMZFo6IQ6XU\n"
  "5MsI+yMRQ+hDKXJioaldXgjUkK642M4UwtBV8ob2xJNDd2ZhwLnoQdeXeGADbkpy\n"
  "rqXRfboQnoZsG4q5WTP468SQvvG5\n"
  "-----END CERTIFICATE-----\n";

#endif
