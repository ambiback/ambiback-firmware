// Host test of the Hue Entertainment client (huedtls.cpp, huestream.h) against OpenSSL.
// Needs Linux, openssl 3 and mbedTLS (2.x or 3.x) headers and sources or libraries:
//   g++ -DENABLE_HUE -I. tests/hue_dtls_test.cpp huedtls.cpp -lmbedtls -lmbedx509 -lmbedcrypto -lssl -lcrypto -o /tmp/hue_dtls_test
//   /tmp/hue_dtls_test
// The keys in here are made up for the test.
#include "huedtls.h"
#include "huestream.h"

#include <arpa/inet.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

#define KEY "00112233445566778899aabbccddeeff"
#define IDENT "test-user"

static int g_iFail = 0;
static void check(bool bOk, const char* pszWhat) {
  printf("%s %s\n", (bOk ? "ok  " : "FAIL"), pszWhat);
  if (!bOk) g_iFail++;
}
static unsigned long now() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000UL + ts.tv_nsec / 1000000UL;
}
static sockaddr_in addrOf(int iPort) {
  sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_port = htons(iPort);
  a.sin_addr.s_addr = inet_addr("127.0.0.1");
  return a;
}
static void report(const HueDtls& d) {
  char sz[128];
  d.GetErrorText(sz, sizeof(sz));
  printf("     %lu ms, attempts %d, error %d %s, alert %d/%s, state %d, sent %u, received %u\n", d.GetHandshakeMs(), d.GetAttempts(),
    d.GetLastError(), sz, d.GetAlert(), HueDtls::AlertName(d.GetAlert()), d.GetHandshakeState(), d.GetSentDatagrams(), d.GetReceivedDatagrams());
}

// openssl s_server, stdout is read back
struct Server {
  pid_t pid;
  int fd;      // its stdout
  int fdIn;    // its stdin
  std::string out;
  Server(int iPort, const char* pszCipher) {
    int p[2], q[2];
    if (pipe(p) != 0 || pipe(q) != 0) exit(2);
    pid = fork();
    if (pid == 0) {
      dup2(p[1], 1); dup2(p[1], 2); dup2(q[0], 0);
      close(p[0]); close(q[1]);
      char szPort[16];
      snprintf(szPort, sizeof(szPort), "%d", iPort);
      execlp("openssl", "openssl", "s_server", "-dtls1_2", "-listen", "-nocert", "-psk_identity", IDENT, "-psk", KEY,
        "-cipher", pszCipher, "-port", szPort, NULL);
      _exit(127);
    }
    close(p[1]); close(q[0]);
    fd = p[0]; fdIn = q[1];
    waitFor("ACCEPT", 3000);
  }
  bool waitFor(const std::string& what, int iMs) {
    unsigned long nEnd = now() + iMs;
    while (out.find(what) == std::string::npos) {
      pollfd pf = { fd, POLLIN, 0 };
      if (now() >= nEnd || poll(&pf, 1, 100) < 0) return false;
      if (pf.revents & (POLLIN | POLLHUP)) {
        char buf[4096];
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n <= 0) return out.find(what) != std::string::npos;
        out.append(buf, n);
      }
    }
    return true;
  }
  ~Server() { kill(pid, SIGKILL); waitpid(pid, NULL, 0); close(fd); close(fdIn); }
};

// UDP relay that drops the first datagrams of each direction
struct Relay {
  pid_t pid;
  Relay(int iPort, int iTarget, int iDropUp, int iDropDown) {
    pid = fork();
    if (pid != 0) { usleep(100000); return; }
    int s = socket(AF_INET, SOCK_DGRAM, 0), t = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a = addrOf(iPort), b = addrOf(iTarget), from;
    if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || connect(t, (sockaddr*)&b, sizeof(b)) != 0) _exit(1);
    socklen_t l = sizeof(from);
    unsigned char buf[2048];
    pollfd pf[2] = { { s, POLLIN, 0 }, { t, POLLIN, 0 } };
    while (poll(pf, 2, -1) >= 0) {
      if (pf[0].revents & POLLIN) {
        l = sizeof(from);
        ssize_t n = recvfrom(s, buf, sizeof(buf), 0, (sockaddr*)&from, &l);
        if (n > 0 && iDropUp-- <= 0) (void) !send(t, buf, n, 0);
      }
      if (pf[1].revents & POLLIN) {
        ssize_t n = recv(t, buf, sizeof(buf), 0);
        if (n > 0 && iDropDown-- <= 0) (void) !sendto(s, buf, n, 0, (sockaddr*)&from, l);
      }
    }
    _exit(0);
  }
  ~Relay() { kill(pid, SIGKILL); waitpid(pid, NULL, 0); }
};

// Server that answers one handshake, reads one packet and then closes the session like the bridge does
static unsigned int serverPsk(SSL*, const char*, unsigned char* pbKey, unsigned int) {
  for (int i = 0; i < 16; i++) pbKey[i] = (unsigned char)(i * 0x11);
  return 16;
}
static pid_t closingServer(int iPort) {
  pid_t pid = fork();
  if (pid != 0) { usleep(200000); return pid; }
  SSL_CTX* ctx = SSL_CTX_new(DTLS_server_method());
  SSL_CTX_set_cipher_list(ctx, "PSK-AES128-GCM-SHA256");
  SSL_CTX_set_psk_server_callback(ctx, serverPsk);
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a = addrOf(iPort), from;
  socklen_t l = sizeof(from);
  unsigned char buf[2048];
  if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || recvfrom(s, buf, sizeof(buf), MSG_PEEK, (sockaddr*)&from, &l) < 0 ||
      connect(s, (sockaddr*)&from, l) != 0) _exit(1);
  SSL* ssl = SSL_new(ctx);
  BIO* bio = BIO_new_dgram(s, BIO_NOCLOSE);
  BIO_ctrl_set_connected(bio, &from);
  SSL_set_bio(ssl, bio, bio);
  if (SSL_accept(ssl) != 1 || SSL_read(ssl, buf, sizeof(buf)) <= 0) _exit(2);
  SSL_shutdown(ssl);
  sleep(5);
  _exit(0);
}

static void testPacket() {
  uint8_t buf[HUE_STREAM_MAX_LENGTH + 4];
  memset(buf, 0xEE, sizeof(buf));
  size_t len = hueStreamBegin(buf);
  len = hueStreamAddLight(buf, len, 5, 0xFF, 0x80, 0x01);
  len = hueStreamAddLight(buf, len, 300, 1, 2, 3);
  static const uint8_t expect[] = { 'H','u','e','S','t','r','e','a','m', 1, 0, 0, 0, 0, 0, 0,
    0, 0, 5, 0xFF, 0, 0x80, 0, 0x01, 0,   0, 1, 44, 1, 0, 2, 0, 3, 0 };
  check(len == sizeof(expect) && memcmp(buf, expect, len) == 0, "packet is byte exact");
  for (int i = 0; i < 50; i++) len = hueStreamAddLight(buf, len, i, 1, 1, 1);
  check(len == 106 && buf[106] == 0xEE && buf[109] == 0xEE, "more than 10 lights do not overflow the packet");
}

static void testClientHello() {
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  sockaddr_in a = addrOf(24101);
  if (bind(s, (sockaddr*)&a, sizeof(a)) != 0) exit(2);
  HueDtls d;
  int iRet = d.Connect("127.0.0.1", 24101, IDENT, KEY, 300);
  unsigned char buf[2048];
  ssize_t n = recv(s, buf, sizeof(buf), MSG_DONTWAIT);
  close(s);
  report(d);
  check(iRet == HUE_DTLS_ERR_NO_ANSWER && !d.Connected(), "silent server is reported as no answer");
  // record 13, handshake 12, version 2, random 32, session id, cookie, ciphers
  int pos = 25 + 2 + 32;
  pos += 1 + buf[pos];
  pos += 1 + buf[pos];
  int iCipherBytes = (buf[pos] << 8) | buf[pos + 1];
  printf("     ClientHello %d bytes, %d cipher suite(s)\n", (int) n, iCipherBytes / 2);
  check(n > 60 && n < 250 && buf[0] == 22 && buf[1] == 0xFE && buf[13] == 1, "ClientHello is one small DTLS record");
  bool bOnly = (buf[pos + 2] == 0x00 && buf[pos + 3] == 0xA8);
  for (int i = 2; i < iCipherBytes; i += 2)   // only the renegotiation signal may follow
    bOnly = bOnly && buf[pos + 2 + i] == 0x00 && buf[pos + 3 + i] == 0xFF;
  check(iCipherBytes <= 4 && bOnly, "only TLS_PSK_WITH_AES_128_GCM_SHA256 is offered");
  int c = pos + 2 + iCipherBytes;
  c += 1 + buf[c];
  bool bSni = false;
  for (int e = c + 2; e + 4 <= n; e += 4 + ((buf[e + 2] << 8) | buf[e + 3]))
    bSni = bSni || (buf[e] == 0 && buf[e + 1] == 0);
  check(!bSni, "no server name extension");
}

int main() {
  signal(SIGPIPE, SIG_IGN);
  testPacket();
  testClientHello();

  uint8_t pkt[HUE_STREAM_MAX_LENGTH];
  size_t len = hueStreamAddLight(pkt, hueStreamBegin(pkt), 7, 'R', 'G', 'B');
  {
    Server s(24102, "PSK-AES128-GCM-SHA256:@SECLEVEL=0");
    HueDtls d;
    int iRet = d.Connect("127.0.0.1", 24102, IDENT, KEY, 5000);
    report(d);
    check(iRet == 0 && d.Connected() && strstr(d.GetCipher(), "PSK-WITH-AES-128-GCM-SHA256"), "handshake with cookie");
    check(d.GetAttempts() == 1 && d.GetReceivedDatagrams() >= 3, "one attempt, HelloVerifyRequest answered");
    bool bSent = true;
    for (int i = 0; i < 50; i++) bSent = d.Send(pkt, len) == (int) len && bSent;
    check(bSent, "50 packets sent");
    // s_server prints the payload
    check(s.waitFor(std::string((const char*) pkt, len), 2000), "server received the HueStream packet unchanged");
  }
  {
    pid_t pid = closingServer(24100);
    HueDtls d;
    check(d.Connect("127.0.0.1", 24100, IDENT, KEY, 5000) == 0, "handshake");
    int iLost = 0;
    for (int i = 0; i < 100 && iLost >= 0; i++) { usleep(20000); iLost = d.Send(pkt, len); }
    report(d);
    check(iLost < 0 && !d.Connected() && d.GetAlert() == 0, "session closed by the server is noticed");
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
  }
  {
    Server s(24103, "PSK-AES128-GCM-SHA256:@SECLEVEL=0");
    HueDtls d;
    check(d.Connect("127.0.0.1", 24103, IDENT, "ffffffffffffffffffffffffffffffff", 3000) != 0, "wrong client key fails");
    report(d);
    check(d.GetLastError() == HUE_DTLS_ERR_REJECTED, "wrong key is told apart from no answer");
  }
  {
    Server s(24104, "PSK-AES256-GCM-SHA384:@SECLEVEL=0");
    HueDtls d;
    check(d.Connect("127.0.0.1", 24104, IDENT, KEY, 1500) != 0, "no common cipher fails");
    report(d);
    check(d.GetAlert() == 40, "handshake_failure alert is reported");
  }
  for (int up = 0; up <= 2; up++) {
    for (int down = 0; down <= 2; down++) {
      Server s(24105 + up * 3 + down, "PSK-AES128-GCM-SHA256:@SECLEVEL=0");
      Relay r(24205 + up * 3 + down, 24105 + up * 3 + down, up, down);
      HueDtls d;
      int iRet = d.Connect("127.0.0.1", 24205 + up * 3 + down, IDENT, KEY, 10000);
      char sz[80];
      snprintf(sz, sizeof(sz), "handshake with %d/%d lost datagrams (%lu ms)", up, down, d.GetHandshakeMs());
      check(iRet == 0, sz);
      if (iRet != 0) report(d);
    }
  }
  {
    // Nobody listens yet, the bridge opens the port a moment later
    HueDtls d;
    pid_t pid = fork();
    if (pid == 0) { sleep(1); { Server s(24120, "PSK-AES128-GCM-SHA256:@SECLEVEL=0"); sleep(6); } _exit(0); }
    int iRet = d.Connect("127.0.0.1", 24120, IDENT, KEY, 10000);
    report(d);
    check(iRet == 0, "port that opens late is reached");
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    (void) !system("pkill -f 'openssl s_server.*-port 24120'");
  }
  {
    HueDtls d;
    check(d.Connect("127.0.0.1", 24199, IDENT, "", 2000) == HUE_DTLS_ERR_KEY, "missing key");
    check(d.Connect("127.0.0.1", 24199, IDENT, "xyz0", 2000) == HUE_DTLS_ERR_KEY, "key that is not hex");
    check(d.Connect("127.0.0.1", 24199, "", KEY, 2000) == HUE_DTLS_ERR_KEY, "missing user");
    check(d.Connect("bridge", 24199, IDENT, KEY, 2000) == HUE_DTLS_ERR_ADDRESS, "host name instead of address");
    unsigned long t = now();
    check(d.Connect("127.0.0.1", 24199, IDENT, KEY, 2000) == HUE_DTLS_ERR_NO_ANSWER && now() - t < 2600, "timeout is kept");
  }
  printf("%s\n", g_iFail == 0 ? "ALL PASSED" : "FAILED");
  return g_iFail != 0;
}
