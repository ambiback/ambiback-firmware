// Host test of the Hue API version 2 parsers and packets (huearea.h, huestream.h):
//   g++ -Wall -Wextra -I. tests/hue_area_test.cpp -o /tmp/hue_area_test && /tmp/hue_area_test
// All IDs in here are made up for the test.
#include "huestream.h"
#include <stdio.h>
#include <string>

static int g_iFail = 0;
static void check(bool bOk, const char* pszWhat) {
  printf("%s %s\n", (bOk ? "ok  " : "FAIL"), pszWhat);
  if (!bOk) g_iFail++;
}
static void feed(HueJsonReader& r, const std::string& s) { for (char c : s) r.Feed(c); }

#define A1 "11111111-1111-4111-8111-111111111111"
#define A2 "22222222-2222-4222-8222-222222222222"
#define S1 "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa1"
#define S2 "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa2"
#define S3 "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa3"

static std::string channel(int i, const char* rid) {
  return "{\"channel_id\":" + std::to_string(i) + ",\"position\":{\"x\":-0.66698,\"y\":0.0,\"z\":0.0},\"members\":[{\"service\":{\"rid\":\"" +
    rid + "\",\"rtype\":\"entertainment\"},\"index\":0}]}";
}
// Same order of keys as a bridge BSB002 sends them
static std::string area(const char* id, const char* v1, const std::string& name, const std::string& channels) {
  return std::string("{\"id\":\"") + id + "\",\"type\":\"entertainment_configuration\",\"id_v1\":\"" + v1 + "\",\"name\":\"" + name +
    "\",\"active_streamer\":{\"rid\":\"" S3 "\",\"rtype\":\"auth_v1\"},\"status\":\"inactive\",\"metadata\":{\"name\":\"" + name +
    "\"},\"stream_proxy\":{\"mode\":\"auto\",\"node\":{\"rid\":\"" S3 "\",\"rtype\":\"entertainment\"}},\"channels\":[" + channels +
    "],\"locations\":{\"service_locations\":[{\"service\":{\"rid\":\"" S1 "\"},\"positions\":[{\"x\":0.0}]}]},\"light_services\":[{\"rid\":\"" S2 "\"}]}";
}
static std::string service(const char* id, const char* v1) {
  return std::string("{\"id\":\"") + id + "\"," + (v1 ? std::string("\"id_v1\":\"") + v1 + "\"," : "") +
    "\"owner\":{\"rid\":\"" A1 "\",\"rtype\":\"device\"},\"renderer\":true,\"segments\":{\"segments\":[{\"start\":0,\"length\":1}]},\"type\":\"entertainment\"}";
}

int main() {
  std::string list = "{\"data\":[" + area(A1, "/groups/20", "Quote \\\" } ] , id_v1", channel(0, S3)) + "," +
    area(A2, "/groups/204", "AmbiBack", channel(0, S1) + "," + channel(1, S2) + "," + channel(4, S2)) + "," +
    area(A1, "/groups/205", "Last", channel(0, S3)) + "],\"errors\":[]}";
  std::string services = "{\"errors\":[],\"data\":[" + service(S3, NULL) + "," + service(S2, "/lights/300") + "," + service(S1, "/lights/2") + "]}";
  HueArea a;
  {
    HueAreaReader r(204, &a);
    feed(r, list);
    check(a.bFound && strcmp(a.szID, A2) == 0, "area is found by its old group ID");
    check(a.iChannels == 3 && a.channels[0].bChannel == 0 && a.channels[2].bChannel == 4, "channels of this area only");
    check(hueAreaMapped(&a) == 0, "no light is known yet");
    HueServiceReader s(&a);
    feed(s, services);
    check(a.channels[0].iLight == 2 && a.channels[1].iLight == 300 && a.channels[2].iLight == 300 && hueAreaMapped(&a) == 3, "channels know their light");
  }
  {
    uint8_t buf[HUE_STREAM2_MAX_LENGTH + 4];
    memset(buf, 0xEE, sizeof(buf));
    size_t len = hueStream2Begin(buf, 7, &a);
    len = hueStream2AddLight(buf, len, &a, 2, 0xFF, 0x80, 0x01);
    len = hueStream2AddLight(buf, len, &a, 300, 1, 2, 3);
    len = hueStream2AddLight(buf, len, &a, 99, 9, 9, 9);
    static const uint8_t head[] = { 'H','u','e','S','t','r','e','a','m', 2, 0, 7, 0, 0, 0, 0 };
    static const uint8_t tail[] = { 0, 0xFF, 0xFF, 0x80, 0x80, 1, 1,  1, 1, 1, 2, 2, 3, 3,  4, 1, 1, 2, 2, 3, 3 };
    check(len == 52 + sizeof(tail) && memcmp(buf, head, 16) == 0 && memcmp(buf + 16, A2, 36) == 0 && memcmp(buf + 52, tail, sizeof(tail)) == 0, "packet is byte exact");
    for (int i = 0; i < 50; i++) len = hueStream2AddLight(buf, len, &a, 300, 1, 1, 1);
    check(len == HUE_STREAM2_MAX_LENGTH && buf[HUE_STREAM2_MAX_LENGTH] == 0xEE, "packet does not overflow");
  }
  {
    HueArea b;
    HueAreaReader r(999, &b);
    feed(r, list);
    check(!b.bFound && hueAreaMapped(&b) == 0, "unknown group is not found");
    HueAreaReader cut(204, &b);
    feed(cut, list.substr(0, list.find("/groups/204") + 60));
    check(!b.bFound, "answer that is cut off is not used");
    HueAreaReader html(204, &b);
    feed(html, "<html>]]]}}}}{{{{{{{{{{{{{{{{{{{[[[[\"" + std::string(500, 'x') + "\":\"\",,,}}}}</html>");
    check(!b.bFound, "anything else is no area");
  }
  {
    std::string many;
    for (int i = 0; i < 40; i++) many += (i ? "," : "") + channel(i, S1);
    HueArea b;
    HueAreaReader r(204, &b);
    feed(r, "{\"data\":[" + area(A2, "/groups/204", "x", many) + "]}");
    check(b.bFound && b.iChannels == HUE_AREA_MAX_CHANNELS, "more channels than allowed do not overflow");
  }
  printf("%s\n", g_iFail == 0 ? "ALL PASSED" : "FAILED");
  return g_iFail != 0;
}
