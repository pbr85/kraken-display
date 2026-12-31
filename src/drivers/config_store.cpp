#include "config_store.h"

#include <Arduino.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace config_store {

// What values() holds when no file has been accepted: before the first
// load(), which the product skips when the card does not mount, and after a
// refused one. No network, no credentials, no watchlist, no alarms, night
// mode off.
Values defaults() {
  Values v;
  memset(&v, 0, sizeof(v));
  memcpy(v.fiat, "EUR", 4);
  v.chart_interval = 60;
  memcpy(v.timezone, "Europe/Berlin", 14);
  v.night_from = -1;
  v.night_to = -1;
  v.alarm_wake = 1;
  return v;
}

namespace {

Values g_v = defaults();
bool g_missing = false;
char g_err[128] = "";

void setError(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_err, sizeof(g_err), fmt, ap);
  va_end(ap);
}

char *trim(char *s) {
  while (*s == ' ' || *s == '\t') {
    ++s;
  }
  char *end = s + strlen(s);
  while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' ||
                     end[-1] == '\n')) {
    --end;
  }
  *end = '\0';
  return s;
}

// Copies with an explicit length check. Returns false rather than truncating:
// a half-copied secret fails later, somewhere unrelated, and looks like the
// remote system's fault.
bool assign(char *dst, size_t cap, const char *src) {
  const size_t n = strlen(src);
  if (n + 1 > cap) {
    return false;
  }
  memcpy(dst, src, n + 1);
  return true;
}

// alarm = XBT/EUR above 60000 do0
bool parseAlarm(char *value, Values *out) {
  if (out->alarm_count >= MAX_ALARMS) {
    setError("more than %u alarms", static_cast<unsigned>(MAX_ALARMS));
    return false;
  }
  char pair[MAX_PAIR];
  // Wide enough that a wrong word is captured whole. At %7s an over-long
  // direction was truncated, the leftover character then broke the %f, and
  // the user got "alarm needs: <pair> <above|below> ..." instead of being
  // told which word was wrong. Right outcome, useless message.
  char dir[16];
  char where[8] = "do0";
  // The fifth conversion only detects that something follows the output.
  char extra[2];
  const int n = sscanf(value, "%23s %15s %f %7s %1s", pair, dir,
                       &out->alarms[out->alarm_count].level, where, extra);
  if (n < 3) {
    setError("alarm needs: <pair> <above|below> <level> [do0|do1|none]");
    return false;
  }
  const bool above = strcmp(dir, "above") == 0;
  if (!above && strcmp(dir, "below") != 0) {
    setError("alarm direction must be 'above' or 'below', got '%s'", dir);
    return false;
  }
  if (!assign(out->alarms[out->alarm_count].pair, MAX_PAIR, pair)) {
    setError("alarm pair too long");
    return false;
  }
  // Until 2026-12-28 anything but exactly "do1" selected DO0 without a word:
  // "DO1" and "do2" drove the wrong relay, and "60000,5" became 60000 on DO0
  // because the ",5" was read as the output. Upper case is accepted because
  // the glass, the serial report and the docs all write DO0/DO1; nothing
  // else is, and neither is text after the output (a '#' there is not a
  // comment in this format).
  const bool do1 = strcasecmp(where, "do1") == 0;
  const bool none = strcasecmp(where, "none") == 0;
  if (!do1 && !none && strcasecmp(where, "do0") != 0) {
    setError("alarm output must be 'do0', 'do1' or 'none', got '%s'", where);
    return false;
  }
  if (n > 4) {
    setError("alarm has text after the output '%s'", where);
    return false;
  }
  out->alarms[out->alarm_count].above = above;
  out->alarms[out->alarm_count].output = none ? NO_OUTPUT : (do1 ? 1 : 0);
  ++out->alarm_count;
  return true;
}

}  // namespace

bool parse(const char *path, Values *out, bool *missing) {
  *out = defaults();
  if (missing != nullptr) {
    *missing = false;
  }
  g_err[0] = '\0';

  FILE *f = fopen(path, "r");
  if (f == nullptr) {
    const int e = errno;
    if (missing != nullptr) {
      *missing = (e == ENOENT);
    }
    setError("cannot open %s: %s", path, strerror(e));
    return false;
  }

  char line[256];
  int lineno = 0;
  bool ok = true;
  while (fgets(line, sizeof(line), f) != nullptr) {
    ++lineno;
    char *p = trim(line);
    if (*p == '\0' || *p == '#') {
      continue;
    }
    char *eq = strchr(p, '=');
    if (eq == nullptr) {
      setError("line %d: expected 'key = value'", lineno);
      ok = false;
      break;
    }
    *eq = '\0';
    char *key = trim(p);
    char *value = trim(eq + 1);
    bool fit = true;
    if (strcmp(key, "wifi_ssid") == 0) {
      fit = assign(out->wifi_ssid, MAX_SSID, value);
    } else if (strcmp(key, "wifi_pass") == 0) {
      fit = assign(out->wifi_pass, MAX_PASS, value);
    } else if (strcmp(key, "api_key") == 0) {
      fit = assign(out->api_key, MAX_API_KEY, value);
    } else if (strcmp(key, "api_secret") == 0) {
      fit = assign(out->api_secret, MAX_API_SECRET, value);
    } else if (strcmp(key, "fiat") == 0) {
      fit = assign(out->fiat, sizeof(out->fiat), value);
    } else if (strcmp(key, "night_from") == 0 || strcmp(key, "night_to") == 0) {
      const int v = atoi(value);
      if (v < 0 || v > 23) {
        setError("line %d: %s must be an hour 0-23", lineno, key);
        ok = false;
        break;
      }
      (key[6] == 'f' ? out->night_from : out->night_to) = static_cast<int8_t>(v);
    } else if (strcmp(key, "alarm_wake") == 0) {
      const bool on = strcasecmp(value, "on") == 0;
      if (!on && strcasecmp(value, "off") != 0) {
        setError("line %d: alarm_wake must be 'on' or 'off'", lineno);
        ok = false;
        break;
      }
      out->alarm_wake = on ? 1 : 0;
    } else if (strcmp(key, "timezone") == 0) {
      fit = assign(out->timezone, sizeof(out->timezone), value);
    } else if (strcmp(key, "chart_interval") == 0) {
      const int v = atoi(value);
      // Kraken's OHLC intervals, nothing else: a wrong one is refused here
      // rather than as an empty chart later.
      if (v != 1 && v != 5 && v != 15 && v != 30 && v != 60 && v != 240 && v != 1440) {
        setError("line %d: chart_interval must be 1, 5, 15, 30, 60, 240 or 1440", lineno);
        ok = false;
        break;
      }
      out->chart_interval = static_cast<uint16_t>(v);
    } else if (strcmp(key, "watch") == 0) {
      if (out->watch_count >= MAX_WATCH) {
        setError("line %d: more than %u watch pairs", lineno,
                 static_cast<unsigned>(MAX_WATCH));
        ok = false;
        break;
      }
      fit = assign(out->watch[out->watch_count], MAX_PAIR, value);
      if (fit) {
        ++out->watch_count;
      }
    } else if (strcmp(key, "alarm") == 0) {
      if (!parseAlarm(value, out)) {
        // parseAlarm set the message; prepend the line number.
        char detail[128];
        snprintf(detail, sizeof(detail), "line %d: %s", lineno, g_err);
        assign(g_err, sizeof(g_err), detail);
        ok = false;
        break;
      }
    } else {
      // Unknown keys are refused rather than ignored. A typo in 'api_secret'
      // would otherwise leave the device silently unauthenticated.
      //
      // The key is not quoted. It is whatever stands before the first '=',
      // and with the '=' forgotten that is the value: "api_secret Ab...==" is
      // the "key" up to the base64 padding. Until 2026-12-28 this message
      // put the whole secret on serial; it now also goes to the glass.
      setError("line %d: unknown key (the word before '=' is not one this file knows)", lineno);
      ok = false;
      break;
    }

    if (!fit) {
      // Deliberately does not echo the value: this branch is reachable for
      // wifi_pass and api_secret.
      setError("line %d: value for '%s' is too long", lineno, key);
      ok = false;
      break;
    }
  }
  fclose(f);

  // Wipe the line buffer: the last line read may have been a secret.
  memset(line, 0, sizeof(line));

  if (!ok) {
    // A refused file is not used in part. Until 2026-12-28 only the secrets
    // were wiped here, and the SSID, watchlist, alarms and night hours read
    // before the bad line stayed in values(). This overwrites the secrets
    // too.
    *out = defaults();
    return false;
  }
  g_err[0] = '\0';
  return true;
}

bool parseAlarms(const char *path, Values *out) {
  FILE *f = fopen(path, "r");
  if (f == nullptr) {
    return true;  // nothing saved yet: normal
  }
  char line[160];
  int lineno = 0;
  bool ok = true;
  while (fgets(line, sizeof(line), f) != nullptr) {
    ++lineno;
    char *p = trim(line);
    if (*p == '\0' || *p == '#') {
      continue;
    }
    char *eq = strchr(p, '=');
    if (eq == nullptr || strcmp(trim((*eq = '\0', p)), "alarm") != 0) {
      setError("%s line %d: only 'alarm = ...' lines belong here", path, lineno);
      ok = false;
      break;
    }
    if (!parseAlarm(trim(eq + 1), out)) {
      // parseAlarm set the message; say where, as load() does.
      char detail[128];
      snprintf(detail, sizeof(detail), "%s line %d: %s", path, lineno, g_err);
      setError("%s", detail);
      ok = false;
      break;
    }
  }
  fclose(f);
  return ok;
}

bool load(const char *path) { return parse(path, &g_v, &g_missing); }

bool loadAlarmsFile(const char *path) { return parseAlarms(path, &g_v); }

bool write(FILE *f, const Values &v, bool secrets) {
  if (secrets) {
    fprintf(f, "wifi_ssid = %s\n", v.wifi_ssid);
    if (v.wifi_pass[0] != '\0') {
      fprintf(f, "wifi_pass = %s\n", v.wifi_pass);
    }
    if (v.api_key[0] != '\0') {
      fprintf(f, "api_key = %s\napi_secret = %s\n", v.api_key, v.api_secret);
    }
  }
  fprintf(f, "fiat = %s\nchart_interval = %u\ntimezone = %s\n", v.fiat, static_cast<unsigned>(v.chart_interval), v.timezone);
  if (v.night_from >= 0 && v.night_to >= 0) {
    fprintf(f, "night_from = %d\nnight_to = %d\n", v.night_from, v.night_to);
  }
  fprintf(f, "alarm_wake = %s\n", v.alarm_wake ? "on" : "off");
  for (uint8_t i = 0; i < v.watch_count; ++i) {
    fprintf(f, "watch = %s\n", v.watch[i]);
  }
  for (uint8_t i = 0; i < v.alarm_count; ++i) {
    const Alarm &a = v.alarms[i];
    // Nine digits bring a float back exactly.
    fprintf(f, "alarm = %s %s %.9g %s\n", a.pair, a.above ? "above" : "below", static_cast<double>(a.level),
            a.output == NO_OUTPUT ? "none" : (a.output == 1 ? "do1" : "do0"));
  }
  return ferror(f) == 0;
}

bool same(const Values &a, const Values &b) {
  // One hour alone is no night mode, and is not written.
  const bool na = a.night_from >= 0 && a.night_to >= 0, nb = b.night_from >= 0 && b.night_to >= 0;
  const bool night = na == nb && (!na || (a.night_from == b.night_from && a.night_to == b.night_to));
  if (strcmp(a.wifi_ssid, b.wifi_ssid) != 0 || strcmp(a.wifi_pass, b.wifi_pass) != 0 ||
      strcmp(a.api_key, b.api_key) != 0 || strcmp(a.api_secret, b.api_secret) != 0 || strcmp(a.fiat, b.fiat) != 0 ||
      a.chart_interval != b.chart_interval || strcmp(a.timezone, b.timezone) != 0 || !night ||
      a.alarm_wake != b.alarm_wake || a.watch_count != b.watch_count || a.alarm_count != b.alarm_count) {
    return false;
  }
  for (uint8_t i = 0; i < a.watch_count; ++i) {
    if (strcmp(a.watch[i], b.watch[i]) != 0) {
      return false;
    }
  }
  for (uint8_t i = 0; i < a.alarm_count; ++i) {
    const Alarm &x = a.alarms[i], &y = b.alarms[i];
    if (strcmp(x.pair, y.pair) != 0 || x.level != y.level || x.above != y.above || x.output != y.output) {
      return false;
    }
  }
  return true;
}

void update(const Values &v) {
  memcpy(g_v.fiat, v.fiat, sizeof(g_v.fiat));
  g_v.chart_interval = v.chart_interval;
  memcpy(g_v.timezone, v.timezone, sizeof(g_v.timezone));
  g_v.night_from = v.night_from;
  g_v.night_to = v.night_to;
  memcpy(g_v.watch, v.watch, sizeof(g_v.watch));
  g_v.watch_count = v.watch_count;
  memcpy(g_v.alarms, v.alarms, sizeof(g_v.alarms));
  g_v.alarm_count = v.alarm_count;
  g_v.alarm_wake = v.alarm_wake;
}

bool fileMissing() { return g_missing; }

const Values &values() { return g_v; }

void use(const Values &v) { g_v = v; }

void setAlarms(const Alarm *a, uint8_t n) {
  n = n > MAX_ALARMS ? MAX_ALARMS : n;
  memset(g_v.alarms, 0, sizeof(g_v.alarms));
  memcpy(g_v.alarms, a, n * sizeof(Alarm));
  g_v.alarm_count = n;
}

bool haveWifi() { return g_v.wifi_ssid[0] != '\0'; }

bool haveApiCredentials() {
  return g_v.api_key[0] != '\0' && g_v.api_secret[0] != '\0';
}

void clearSecrets() {
  memset(g_v.wifi_pass, 0, sizeof(g_v.wifi_pass));
  memset(g_v.api_key, 0, sizeof(g_v.api_key));
  memset(g_v.api_secret, 0, sizeof(g_v.api_secret));
}

void report() {
  Serial.printf("  wifi_ssid    : %s\n",
                g_v.wifi_ssid[0] != '\0' ? g_v.wifi_ssid : "(missing)");
  // Secrets: presence only. See the header.
  Serial.printf("  wifi_pass    : %s\n",
                g_v.wifi_pass[0] != '\0' ? "set" : "missing");
  Serial.printf("  api_key      : %s\n",
                g_v.api_key[0] != '\0' ? "set" : "missing");
  Serial.printf("  api_secret   : %s\n",
                g_v.api_secret[0] != '\0' ? "set" : "missing");
  Serial.printf("  fiat         : %s\n", g_v.fiat);
  Serial.printf("  chart        : %u-minute candles\n", static_cast<unsigned>(g_v.chart_interval));
  Serial.printf("  timezone     : %s\n", g_v.timezone);
  if (g_v.night_from >= 0 && g_v.night_to >= 0) {
    Serial.printf("  night        : display off %02d:00-%02d:00, touch wakes it\n", g_v.night_from, g_v.night_to);
  }
  Serial.printf("  watch (%u)   : ", static_cast<unsigned>(g_v.watch_count));
  for (uint8_t i = 0; i < g_v.watch_count; ++i) {
    Serial.printf("%s%s", g_v.watch[i], i + 1 < g_v.watch_count ? ", " : "");
  }
  Serial.println(g_v.watch_count == 0 ? "(none)" : "");
  Serial.printf("  alarms (%u)  :%s\n", static_cast<unsigned>(g_v.alarm_count),
                g_v.alarm_count == 0 ? " (none)" : "");
  for (uint8_t i = 0; i < g_v.alarm_count; ++i) {
    Serial.printf("      %s %s %.9g -> %s\n", g_v.alarms[i].pair, g_v.alarms[i].above ? "above" : "below",
                  static_cast<double>(g_v.alarms[i].level),
                  g_v.alarms[i].output == NO_OUTPUT ? "display" : (g_v.alarms[i].output == 1 ? "DO1" : "DO0"));
  }
}

const char *lastError() { return g_err; }

}  // namespace config_store
