#pragma once

// Home Wi-Fi networks: byte-level helpers with no device includes (test/host builds them).
// base64url (RFC 4648 §5, no padding), HUENET percent-decoding, JSON strings with `\u` escapes,
// and credential ids.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// --- base64url ---

inline int wifiB64Val(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '-') return 62;
  if (c == '_') return 63;
  return -1;
}

// Strict: base64url alphabet only, no `=`, no whitespace, and unused trailing bits must be zero.
// Returns the decoded length, or -1.
inline int wifiB64UrlDecode(const char *in, size_t inLen, uint8_t *out, size_t outCap) {
  if (!in || (inLen % 4) == 1) {
    return -1;
  }
  const size_t outLen = (inLen * 6) / 8;
  if (outLen > outCap) {
    return -1;
  }
  uint32_t acc = 0;
  int bits = 0;
  size_t o = 0;
  for (size_t i = 0; i < inLen; i++) {
    const int v = wifiB64Val(in[i]);
    if (v < 0) {
      return -1;
    }
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out[o++] = static_cast<uint8_t>((acc >> bits) & 0xFF);
    }
  }
  if (bits > 0 && (acc & ((1u << bits) - 1u)) != 0) {
    return -1;  // non-canonical: leftover bits set
  }
  return static_cast<int>(o);
}

// out must hold ceil(len * 4 / 3) + 1 bytes.
inline size_t wifiB64UrlEncode(const uint8_t *in, size_t len, char *out) {
  static const char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  size_t o = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (size_t i = 0; i < len; i++) {
    acc = (acc << 8) | in[i];
    bits += 8;
    while (bits >= 6) {
      bits -= 6;
      out[o++] = kAlpha[(acc >> bits) & 0x3F];
    }
  }
  if (bits > 0) {
    out[o++] = kAlpha[(acc << (6 - bits)) & 0x3F];
  }
  out[o] = 0;
  return o;
}

// --- HUENET fields: percent-decoding ---

inline int wifiHexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

enum WifiPctResult { WIFI_PCT_OK = 0, WIFI_PCT_ENCODING, WIFI_PCT_TOO_LONG };

// Decodes [in, in + inLen) into out (at most maxLen bytes, then a NUL). Upper- and lowercase hex.
// ENCODING: a broken `%` sequence, a byte outside printable ASCII, or a decoded NUL (a Wi-Fi name
// or password cannot carry one). TOO_LONG: more than maxLen bytes after decoding.
inline WifiPctResult wifiPctDecode(const char *in, size_t inLen, uint8_t *out, size_t maxLen, size_t *outLen) {
  size_t o = 0;
  bool tooLong = false;
  for (size_t i = 0; i < inLen; i++) {
    const uint8_t c = static_cast<uint8_t>(in[i]);
    uint8_t b = c;
    if (c < 0x21 || c > 0x7E) {
      return WIFI_PCT_ENCODING;
    }
    if (c == '%') {
      if (i + 2 >= inLen) {
        return WIFI_PCT_ENCODING;
      }
      const int hi = wifiHexVal(in[i + 1]);
      const int lo = wifiHexVal(in[i + 2]);
      if (hi < 0 || lo < 0) {
        return WIFI_PCT_ENCODING;
      }
      b = static_cast<uint8_t>((hi << 4) | lo);
      if (b == 0) {
        return WIFI_PCT_ENCODING;
      }
      i += 2;
    }
    if (o < maxLen) {
      out[o] = b;
    } else {
      tooLong = true;
    }
    o++;
  }
  if (tooLong) {
    return WIFI_PCT_TOO_LONG;
  }
  out[o] = 0;
  *outLen = o;
  return WIFI_PCT_OK;
}

// --- JSON strings ---

inline void wifiUtf8Put(uint32_t cp, uint8_t *out, size_t &o) {
  if (cp < 0x80) {
    out[o++] = static_cast<uint8_t>(cp);
  } else if (cp < 0x800) {
    out[o++] = static_cast<uint8_t>(0xC0 | (cp >> 6));
    out[o++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out[o++] = static_cast<uint8_t>(0xE0 | (cp >> 12));
    out[o++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    out[o++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
  } else {
    out[o++] = static_cast<uint8_t>(0xF0 | (cp >> 18));
    out[o++] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
    out[o++] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
    out[o++] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
  }
}

inline bool wifiHex4(const char *p, uint32_t *v) {
  uint32_t r = 0;
  for (int i = 0; i < 4; i++) {
    const int h = wifiHexVal(p[i]);
    if (h < 0) {
      return false;
    }
    r = (r << 4) | static_cast<uint32_t>(h);
  }
  *v = r;
  return true;
}

// *pp points at the opening quote. Decodes the string (all JSON escapes, `\u` with surrogate
// pairs, to UTF-8) into out (at most maxLen bytes, NUL-terminated) and moves *pp past the closing
// quote. Raw bytes are copied as they are. false: malformed, a control character, a lone
// surrogate, a decoded NUL, or longer than maxLen.
inline bool wifiJsonString(const char **pp, uint8_t *out, size_t maxLen, size_t *outLen) {
  const char *p = *pp;
  if (*p != '"') {
    return false;
  }
  p++;
  size_t o = 0;
  for (;;) {
    const uint8_t c = static_cast<uint8_t>(*p);
    if (c == 0 || c < 0x20) {
      return false;
    }
    if (c == '"') {
      p++;
      break;
    }
    if (c != '\\') {
      if (o >= maxLen) {
        return false;
      }
      out[o++] = c;
      p++;
      continue;
    }
    p++;
    const char e = *p++;
    uint8_t simple = 0;
    switch (e) {
      case '"': simple = '"'; break;
      case '\\': simple = '\\'; break;
      case '/': simple = '/'; break;
      case 'b': simple = '\b'; break;
      case 'f': simple = '\f'; break;
      case 'n': simple = '\n'; break;
      case 'r': simple = '\r'; break;
      case 't': simple = '\t'; break;
      case 'u': break;
      default: return false;
    }
    if (e != 'u') {
      if (o >= maxLen) {
        return false;
      }
      out[o++] = simple;
      continue;
    }
    uint32_t cp = 0;
    if (!wifiHex4(p, &cp)) {
      return false;
    }
    p += 4;
    if (cp >= 0xDC00 && cp <= 0xDFFF) {
      return false;  // lone low surrogate
    }
    if (cp >= 0xD800 && cp <= 0xDBFF) {
      uint32_t lo = 0;
      if (p[0] != '\\' || p[1] != 'u' || !wifiHex4(p + 2, &lo) || lo < 0xDC00 || lo > 0xDFFF) {
        return false;
      }
      p += 6;
      cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
    }
    if (cp == 0) {
      return false;
    }
    const size_t need = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (o + need > maxLen) {
      return false;
    }
    wifiUtf8Put(cp, out, o);
  }
  out[o] = 0;
  *outLen = o;
  *pp = p;
  return true;
}

inline const char *wifiJsonWs(const char *p) {
  while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') {
    p++;
  }
  return p;
}

// Skips one JSON value of any kind starting at p (after whitespace). nullptr: malformed.
inline const char *wifiJsonSkip(const char *p) {
  p = wifiJsonWs(p);
  if (*p == '"') {
    p++;
    while (*p && *p != '"') {
      if (*p == '\\') {
        p++;
        if (!*p) {
          return nullptr;
        }
      }
      p++;
    }
    return *p == '"' ? p + 1 : nullptr;
  }
  if (*p == '{' || *p == '[') {
    int depth = 0;
    bool inStr = false;
    for (; *p; p++) {
      const char c = *p;
      if (inStr) {
        if (c == '\\') {
          if (!p[1]) {
            return nullptr;
          }
          p++;
        } else if (c == '"') {
          inStr = false;
        }
        continue;
      }
      if (c == '"') {
        inStr = true;
      } else if (c == '{' || c == '[') {
        depth++;
      } else if (c == '}' || c == ']') {
        depth--;
        if (depth == 0) {
          return p + 1;
        }
      }
    }
    return nullptr;
  }
  const char *start = p;
  while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') {
    p++;
  }
  return p > start ? p : nullptr;
}

// Finds the value of `key` among the members of the object starting at obj ('{'), without
// looking inside nested values. Returns a pointer to the value (after whitespace), or nullptr.
inline const char *wifiJsonMember(const char *obj, const char *key) {
  const char *p = wifiJsonWs(obj);
  if (*p != '{') {
    return nullptr;
  }
  p = wifiJsonWs(p + 1);
  if (*p == '}') {
    return nullptr;
  }
  const size_t keyLen = strlen(key);
  for (;;) {
    if (*p != '"') {
      return nullptr;
    }
    // Keys we look for are plain ASCII: compare the raw key text.
    const char *k = p + 1;
    const char *kEnd = wifiJsonSkip(p);
    if (!kEnd) {
      return nullptr;
    }
    const bool match = static_cast<size_t>(kEnd - 1 - k) == keyLen && memcmp(k, key, keyLen) == 0;
    p = wifiJsonWs(kEnd);
    if (*p != ':') {
      return nullptr;
    }
    p = wifiJsonWs(p + 1);
    if (match) {
      return p;
    }
    p = wifiJsonSkip(p);
    if (!p) {
      return nullptr;
    }
    p = wifiJsonWs(p);
    if (*p == ',') {
      p = wifiJsonWs(p + 1);
      continue;
    }
    return nullptr;
  }
}

// The body is one whole JSON object: it opens with `{`, that object closes, and only whitespace
// follows. false for a body cut short (a timeout mid-body on weak Wi-Fi): it is no body at all.
inline bool wifiJsonComplete(const char *body) {
  if (!body) {
    return false;
  }
  const char *p = wifiJsonWs(body);
  if (*p != '{') {
    return false;
  }
  const char *end = wifiJsonSkip(p);
  return end && *wifiJsonWs(end) == 0;
}

// --- ids and names ---

// 1–8 characters [a-z0-9].
inline bool wifiIdValid(const char *id) {
  const size_t n = strlen(id);
  if (n < 1 || n > 8) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
      return false;
    }
  }
  return true;
}

// Appends a JSON string with the bytes as they are (raw UTF-8), escaping `"`, `\` and every
// control byte as `\u00XX`, so the console reads back exactly the stored SSID.
template <typename S>
inline void wifiJsonAppendBytes(S &out, const uint8_t *s, size_t n) {
  static const char hex[] = "0123456789abcdef";
  out += '"';
  for (size_t i = 0; i < n; i++) {
    const uint8_t c = s[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c < 0x20) {
      out += "\\u00";
      out += hex[c >> 4];
      out += hex[c & 0x0F];
    } else {
      out += static_cast<char>(c);
    }
  }
  out += '"';
}
