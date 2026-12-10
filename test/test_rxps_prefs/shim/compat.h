#pragma once
// Forced into every file of the env (-include): the libc pieces the Arduino core brings in on the target, and ltoa().
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cstddef>

inline char* ltoa(long value, char* buf, int base) {
  (void)base;   // 10 is the only base the firmware code asks for
  snprintf(buf, 16, "%ld", value);
  return buf;
}
