#include "kraken_rest.h"

#include <Arduino.h>
#include <WiFiClientSecure.h>
#include <mbedtls/base64.h>
#include <psa/crypto.h>
#include <stdio.h>
#include <string.h>

#include "nonce.h"

extern const uint8_t x509_bundle_start[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t x509_bundle_end[] asm("_binary_x509_crt_bundle_end");

namespace kraken_rest {
namespace {

const char *g_err = "";
constexpr const char *HOST = "api.kraken.com";

// Overwrite, then let it go out of scope. The compiler may not elide a plain
// memset on a dying buffer, so go through a volatile pointer.
void wipe(void *p, size_t n) {
  volatile uint8_t *v = static_cast<volatile uint8_t *>(p);
  while (n-- > 0) {
    *v++ = 0;
  }
}

}  // namespace

bool sign(const char *secret_b64, const char *path, uint64_t nonce,
          const char *postdata, char *out, size_t out_len) {
  if (out_len < 89) {
    g_err = "sign: output buffer too small";
    return false;
  }
  uint8_t key[64];
  size_t key_len = 0;
  if (mbedtls_base64_decode(key, sizeof(key), &key_len,
                            reinterpret_cast<const uint8_t *>(secret_b64),
                            strlen(secret_b64)) != 0 ||
      key_len != 64) {
    wipe(key, sizeof(key));
    g_err = "sign: secret is not 64 bytes of base64";
    return false;
  }

  // SHA256(nonce + postdata), nonce as decimal text.
  char nonce_str[24];
  snprintf(nonce_str, sizeof(nonce_str), "%llu",
           static_cast<unsigned long long>(nonce));
  // PSA, because mbedTLS 4 no longer has public SHA-256 and HMAC functions.
  // Repeated calls to psa_crypto_init() are harmless.
  uint8_t digest[32];
  size_t digest_len = 0;
  psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;
  bool ok = psa_crypto_init() == PSA_SUCCESS &&
            psa_hash_setup(&sha, PSA_ALG_SHA_256) == PSA_SUCCESS &&
            psa_hash_update(&sha, reinterpret_cast<const uint8_t *>(nonce_str),
                            strlen(nonce_str)) == PSA_SUCCESS &&
            psa_hash_update(&sha, reinterpret_cast<const uint8_t *>(postdata),
                            strlen(postdata)) == PSA_SUCCESS &&
            psa_hash_finish(&sha, digest, sizeof(digest), &digest_len) ==
                PSA_SUCCESS &&
            digest_len == sizeof(digest);
  psa_hash_abort(&sha);
  if (!ok) {
    wipe(key, sizeof(key));
    g_err = "sign: SHA-256 failed";
    return false;
  }

  // HMAC-SHA512(key, path || digest) — digest as raw bytes.
  const psa_algorithm_t alg = PSA_ALG_HMAC(PSA_ALG_SHA_512);
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
  psa_set_key_algorithm(&attr, alg);
  mbedtls_svc_key_id_t key_id = MBEDTLS_SVC_KEY_ID_INIT;
  const bool imported =
      psa_import_key(&attr, key, key_len, &key_id) == PSA_SUCCESS;
  wipe(key, sizeof(key));
  uint8_t mac[64];
  size_t mac_len = 0;
  psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
  ok = imported && psa_mac_sign_setup(&op, key_id, alg) == PSA_SUCCESS &&
       psa_mac_update(&op, reinterpret_cast<const uint8_t *>(path),
                      strlen(path)) == PSA_SUCCESS &&
       psa_mac_update(&op, digest, sizeof(digest)) == PSA_SUCCESS &&
       psa_mac_sign_finish(&op, mac, sizeof(mac), &mac_len) == PSA_SUCCESS &&
       mac_len == sizeof(mac);
  psa_mac_abort(&op);
  if (imported) {
    // Also wipes the driver's copy of the key.
    psa_destroy_key(key_id);
  }
  if (!ok) {
    g_err = "sign: HMAC failed";
    return false;
  }

  size_t written = 0;
  if (mbedtls_base64_encode(reinterpret_cast<uint8_t *>(out), out_len, &written,
                            mac, sizeof(mac)) != 0) {
    g_err = "sign: base64 encode failed";
    return false;
  }
  out[written] = '\0';
  g_err = "";
  return true;
}

bool privatePost(const char *api_key, const char *secret_b64, const char *path,
                 const char *extra_params, char *body, size_t body_cap,
                 Response *out) {
  memset(out, 0, sizeof(*out));
  if (body_cap > 0) {
    body[0] = '\0';
  }

  const uint64_t n = nonce::next();
  if (n == 0) {
    g_err = "no nonce available";
    return false;
  }
  char postdata[256];
  if (extra_params != nullptr && extra_params[0] != '\0') {
    snprintf(postdata, sizeof(postdata), "nonce=%llu&%s",
             static_cast<unsigned long long>(n), extra_params);
  } else {
    snprintf(postdata, sizeof(postdata), "nonce=%llu",
             static_cast<unsigned long long>(n));
  }
  char api_sign[89];
  if (!sign(secret_b64, path, n, postdata, api_sign, sizeof(api_sign))) {
    return false;
  }

  WiFiClientSecure tls;
  tls.setCACertBundle(x509_bundle_start,
                      static_cast<size_t>(x509_bundle_end - x509_bundle_start));
  tls.setHandshakeTimeout(20);
  if (tls.connect(HOST, 443) != 1) {
    g_err = "TLS connect to api.kraken.com failed";
    return false;
  }
  tls.printf("POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: waveshare-touch43b\r\n"
             "API-Key: %s\r\nAPI-Sign: %s\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\n"
             "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
             path, HOST, api_key, api_sign,
             static_cast<unsigned>(strlen(postdata)), postdata);

  // Status line, then skip headers to the blank line, then collect the body.
  char line[160];
  size_t ln = 0;
  bool in_headers = true;
  bool status_seen = false;
  const uint32_t deadline = millis() + 15000;
  while (millis() < deadline) {
    if (tls.available() <= 0) {
      if (!tls.connected()) {
        break;
      }
      delay(5);
      continue;
    }
    const int ci = tls.read();
    if (ci < 0) {
      continue;
    }
    const char c = static_cast<char>(ci);
    if (in_headers) {
      if (c == '\n') {
        line[ln] = '\0';
        if (!status_seen) {
          status_seen = true;
          // "HTTP/1.1 200 OK"
          const char *sp = strchr(line, ' ');
          out->http_status = sp != nullptr ? atoi(sp + 1) : 0;
        } else if (ln == 0 || (ln == 1 && line[0] == '\r')) {
          in_headers = false;
        }
        ln = 0;
      } else if (ln + 1 < sizeof(line)) {
        line[ln++] = c;
      }
    } else {
      if (out->body_len + 1 < body_cap) {
        body[out->body_len++] = c;
        body[out->body_len] = '\0';
      } else {
        out->body_truncated = true;
      }
    }
  }
  tls.stop();

  if (!status_seen) {
    g_err = "no HTTP status line in the reply";
    return false;
  }

  // Kraken always answers {"error":[...],"result":{...}}. An empty error
  // array is success; otherwise the first string is the reason.
  const char *e = strstr(body, "\"error\":[");
  if (e != nullptr) {
    e += 9;
    if (*e == '"') {
      out->kraken_error = true;
      const char *end = strchr(e + 1, '"');
      const size_t len = end != nullptr ? static_cast<size_t>(end - e - 1) : 0;
      snprintf(out->error, sizeof(out->error), "%.*s",
               static_cast<int>(len < sizeof(out->error) - 1 ? len : sizeof(out->error) - 1),
               e + 1);
    }
  }
  g_err = "";
  return true;
}

bool getWebSocketsToken(const char *api_key, const char *secret_b64,
                        char *token, size_t token_cap, uint32_t *expires_s) {
  static char body[512];
  Response r;
  if (!privatePost(api_key, secret_b64, "/0/private/GetWebSocketsToken",
                   nullptr, body, sizeof(body), &r)) {
    return false;
  }
  if (r.kraken_error) {
    // A copy: lastError() is read after r is gone. Until m32 it pointed into
    // this stack frame.
    static char reason[sizeof(r.error)];
    memcpy(reason, r.error, sizeof(reason));
    g_err = reason;
    return false;
  }
  // The reply is flat and fixed: {"error":[],"result":{"token":"…","expires":900}}.
  // Extracted by hand rather than with cJSON so this driver stays free of
  // an include path that not every environment carries.
  const char *t = strstr(body, "\"token\":\"");
  if (t == nullptr) {
    g_err = "no token in the reply";
    return false;
  }
  t += 9;
  const char *end = strchr(t, '"');
  if (end == nullptr || static_cast<size_t>(end - t) + 1 > token_cap) {
    g_err = "token malformed or too long";
    return false;
  }
  memcpy(token, t, static_cast<size_t>(end - t));
  token[end - t] = '\0';
  const char *e = strstr(body, "\"expires\":");
  *expires_s = e != nullptr ? static_cast<uint32_t>(atoi(e + 10)) : 0;
  memset(body, 0, sizeof(body));
  g_err = "";
  return true;
}

const char *lastError() { return g_err; }

}  // namespace kraken_rest
