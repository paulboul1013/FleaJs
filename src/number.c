#include "internal.h"
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int digit(int ch) {
  int letter = ch | 32;
  return ch >= '0' && ch <= '9'           ? ch - '0'
         : letter >= 'a' && letter <= 'z' ? letter - 'a' + 10
                                          : 36;
}
// Read digits of a power-of-two radix. The bits that do not fit only matter
// to rounding, so one sticky bit stands for them.
static double scan_bits(const char **s, int bits) {
  const char *p = *s;
  uint64_t n = 0;
  int scale = 0, d;
  for (; (d = digit(*p)) < 1 << bits; p++)
    if (n >> 58) {
      n |= d != 0;
      if (scale < 4096)
        scale += bits;
    } else
      n = n << bits | (unsigned)d;
  if (p == *s)
    return NAN;
  *s = p;
  return ldexp((double)n, scale);
}
static int prefix_bits(const char *s) {
  return *s != '0'                    ? 0
         : s[1] == 'x' || s[1] == 'X' ? 4
         : s[1] == 'o' || s[1] == 'O' ? 3
         : s[1] == 'b' || s[1] == 'B' ? 1
                                      : 0;
}
// Read an unsigned number and move past it, or give NaN and stay.
double scan_number(const char **s) {
  const char *p = *s;
  int bits = prefix_bits(p);
  if (bits) {
    p += 2;
    double n = scan_bits(&p, bits);
    if (!isnan(n))
      *s = p;
    return n;
  }
  if (digit(p[*p == '.']) > 9)
    return NAN;
  return strtod(p, (char **)s);
}
double string_number(V text) {
  const char *end = text.o->str + text.o->len, *p = skip_space(text.o->str);
  if (p == end)
    return 0;
  bool minus = *p == '-', sign = minus || *p == '+';
  p += sign;
  double n = NAN;
  if (!strncmp(p, "Infinity", 8)) {
    n = INFINITY;
    p += 8;
  } else if (!sign || !prefix_bits(p))
    n = scan_number(&p);
  return skip_space(p) != end ? NAN : minus ? -n : n;
}
double integer_prefix(Ctx *c, V text, int radix) {
  const char *p = skip_space(text.o->str);
  bool minus = *p == '-';
  p += minus || *p == '+';
  if ((!radix || radix == 16) && prefix_bits(p) == 4) {
    p += 2;
    radix = 16;
  }
  if (!radix)
    radix = 10;
  const char *start = p;
  double n = 0;
  int bits = 0;
  while (1 << bits < radix)
    bits++;
  if (1 << bits == radix)
    n = scan_bits(&p, bits);
  else {
    // Take digits in groups that a double holds exactly.
    unsigned group = 0, scale = 1;
    for (int d; (d = digit(*p)) < radix; p++) {
      if (scale * (unsigned)radix > UINT32_MAX / 36) {
        n = n * scale + group;
        group = 0;
        scale = 1;
      }
      group = group * (unsigned)radix + (unsigned)d;
      scale *= (unsigned)radix;
    }
    n = n * scale + group;
  }
  if (p == start)
    return NAN;
  if (radix == 10 && n >= 0x1p53) {
    // The groups no longer add up exactly.
    V digits = string(c, start, (size_t)(p - start));
    if (digits.tag == STR)
      n = strtod(digits.o->str, NULL);
  }
  return minus ? -n : n;
}

// The fewest digits that still read back as x, and of those the closest.
// Returns how many there are and sets point to where the decimal point goes.
static int shortest(double x, char digits[24], int *point) {
  int fraction;
  bool power = frexp(x, &fraction) == 0.5;
  // Fifteen digits are never too many for a normal number.
  for (int n = x < DBL_MIN ? 0 : 14;; n++) {
    snprintf(digits, 24, "%.*e", n, x);
    if (n < 16 && strtod(digits, NULL) != x) {
      // The gap above a power of two is wider than the gap below.
      uint64_t up = 0;
      if (!power)
        continue;
      for (char *p = digits; *p != 'e'; p++)
        if (*p >= '0' && *p <= '9')
          up = up * 10 + (unsigned)(*p - '0');
      char next[32];
      snprintf(next, sizeof next, "%llue%d", (unsigned long long)up + 1,
               atoi(strchr(digits, 'e') + 1) - n);
      if (strtod(next, NULL) != x)
        continue;
      snprintf(digits, 24, "%.*e", n, strtod(next, NULL));
      snprintf(next, sizeof next, "%llu", (unsigned long long)up + 1);
      digits[0] = next[0];
      if (n)
        memcpy(digits + 2, next + 1, (size_t)n);
    }
    *point = atoi(strchr(digits, 'e') + 1) + 1;
    memmove(digits + 1, digits + 2, (size_t)n);
    int count = n + 1;
    while (count > 1 && digits[count - 1] == '0')
      count--;
    return count;
  }
}
static char *repeat(char *out, char ch, int n) {
  while (n-- > 0)
    *out++ = ch;
  return out;
}
static V decimal(Ctx *c, double x) {
  char digits[24], text[40], *out = text;
  if (x < 0) {
    *out++ = '-';
    x = -x;
  }
  if (x < 0x1p53 && x == floor(x)) {
    snprintf(out, 24, "%.0f", x);
    return str(c, text);
  }
  int point, n = shortest(x, digits, &point);
  if (point > 21 || point < -5) {
    *out++ = digits[0];
    if (n > 1)
      *out++ = '.';
    memcpy(out, digits + 1, (size_t)n - 1);
    snprintf(out + n - 1, 16, "e%+d", point - 1);
    return str(c, text);
  }
  if (point <= 0) {
    out = repeat(repeat(repeat(out, '0', 1), '.', 1), '0', -point);
    point = n;
  }
  int whole = point < n ? point : n;
  memcpy(out, digits, (size_t)whole);
  out = repeat(out + whole, '0', point - whole);
  if (whole < n) {
    *out++ = '.';
    memcpy(out, digits + whole, (size_t)(n - whole));
    out += n - whole;
  }
  return string(c, text, (size_t)(out - text));
}
// Fractions stop at the first digits that lie closer to x than to its
// neighbours.
static V in_radix(Ctx *c, double x, int radix) {
  static const char names[] = "0123456789abcdefghijklmnopqrstuvwxyz";
  enum { POINT = 1100 };
  char text[2 * POINT];
  bool minus = x < 0;
  x = fabs(x);
  double whole = floor(x), rest = x - whole,
         gap = fmax((nextafter(x, INFINITY) - x) / 2, DBL_TRUE_MIN);
  int start = POINT, end = POINT;
  if (rest >= gap) {
    text[end++] = '.';
    do {
      rest *= radix;
      gap *= radix;
      int d = (int)rest;
      rest -= d;
      text[end++] = names[d];
      if ((rest > 0.5 || (rest == 0.5 && d % 2)) && rest + gap > 1) {
        // Round up, carrying over digits that are already the highest.
        while (text[end - 1] == names[radix - 1])
          end--;
        if (text[end - 1] == '.') {
          end--;
          whole++;
        } else
          text[end - 1] = names[digit(text[end - 1]) + 1];
        break;
      }
    } while (rest >= gap);
  }
  // Digits below the precision of the number are zero.
  if (whole >= 0x1p53)
    for (gap = ldexp(1, ilogb(whole) - 52); gap >= radix; gap /= radix) {
      whole /= radix;
      text[--start] = '0';
    }
  do {
    double d = fmod(whole, radix);
    text[--start] = names[(int)d];
    whole = (whole - d) / radix;
  } while (whole > 0);
  if (minus)
    text[--start] = '-';
  return string(c, text + start, (size_t)(end - start));
}
V number_string(Ctx *c, double x, int radix) {
  if (isnan(x))
    return str(c, "NaN");
  if (isinf(x))
    return str(c, x < 0 ? "-Infinity" : "Infinity");
  if (x == 0)
    return str(c, "0");
  return radix == 10 ? decimal(c, x) : in_radix(c, x, radix);
}
