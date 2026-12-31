// Kraken Spot REST, private endpoints: the signature and one POST.
//
// The signature, verbatim from Kraken's docs:
//
//   API-Sign = base64( HMAC-SHA512( key = base64decode(secret),
//                                   msg = path + SHA256(nonce + postdata) ) )
//
// where postdata is the URL-encoded form body and itself begins with
// "nonce=<nonce>". The SHA256 output is concatenated to the path as 32 raw
// bytes, not as hex — that is the mistake every first implementation makes,
// which is why sign() is checked against the docs' published vector before
// it ever touches a real key.
//
// What this module refuses to do: print, log or copy the secret. It is
// decoded into a 64-byte stack buffer for the HMAC and wiped after.
//
// Rate limits (SPEC, "What the Kraken API forces on the design"): a private
// REST call every ~3 s is the sustainable ceiling on the Starter tier. This
// is for the WebSocket token and the occasional Balance, not for polling.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace kraken_rest {

// API-Sign for one request. out must hold 89 bytes (88 base64 + NUL).
// Returns false if the secret does not base64-decode to 64 bytes or the
// output buffer is too small. Pure function; no network, no state.
bool sign(const char *secret_b64, const char *path, uint64_t nonce,
          const char *postdata, char *out, size_t out_len);

struct Response {
  int http_status;       // 0 if no status line was seen
  bool kraken_error;     // true if the "error" array was non-empty
  char error[96];        // first Kraken error string, e.g. EAPI:Invalid key
  size_t body_len;       // bytes of body collected (capped at the buffer)
  bool body_truncated;
};

// POSTs to https://api.kraken.com<path> with nonce=<next nonce> plus any
// extra form parameters, signed with key/secret. The response body lands
// in body[]; the caller decides what, if anything, to show of it.
//
// The nonce comes from nonce::next(); that module must be up, and SNTP
// should have synced first so the nonce sits at the clock rather than at a
// counter that any previous use of the same key from elsewhere may exceed.
bool privatePost(const char *api_key, const char *secret_b64, const char *path,
                 const char *extra_params, char *body, size_t body_cap,
                 Response *out);

// POST /0/private/GetWebSocketsToken. The token authenticates the private
// WebSocket at connect time and is valid for 15 minutes for that purpose;
// a session opened with it stays authenticated after it expires. So this is
// called before each connect, not on a timer. Needs the key's "WebSocket
// interface" permission.
bool getWebSocketsToken(const char *api_key, const char *secret_b64,
                        char *token, size_t token_cap, uint32_t *expires_s);

const char *lastError();

}  // namespace kraken_rest
