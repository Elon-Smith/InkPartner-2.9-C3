#include "portal/dns_packet.h"
#include <cstring>
namespace portal {
std::size_t BuildDnsAnswer(const unsigned char* q, std::size_t n, unsigned char* out, std::size_t cap) {
  // One question, no answer/authority records. Additional records (an EDNS0
  // OPT record from Android, systemd-resolved, dig) are allowed and ignored.
  if (!q || !out || n < 17 || (q[2] & 0xf8) || q[4] || q[5] != 1 || q[6] || q[7] || q[8] || q[9]) return 0;
  std::size_t end = 12;
  while (end < n && q[end]) {
    const unsigned len = q[end];
    if (len > 63 || end + 1 + len >= n) return 0;
    end += len + 1;
  }
  if (end >= n || end - 12 > 253) return 0;
  end += 5;
  // The reply copies only header + question and clears ARCOUNT below, so it
  // answers without an OPT record as RFC 6891 section 7 allows.
  if (end > n || end > cap || q[end - 2] != 0 || q[end - 1] != 1) return 0;
  const bool a = q[end - 4] == 0 && q[end - 3] == 1;
  if (a && end + 16 > cap) return 0;
  memcpy(out, q, end);
  out[2] = 0x80 | (q[2] & 1); out[3] = 0x80;
  memset(out + 6, 0, 6);
  if (!a) return end;
  out[7] = 1;
  const unsigned char record[] = {0xc0,0x0c,0,1,0,1,0,0,0,30,0,4,192,168,4,1};
  memcpy(out + end, record, sizeof(record));
  return end + sizeof(record);
}
}
