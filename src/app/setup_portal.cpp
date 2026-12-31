#include "setup_portal.h"

#include <Arduino.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <stdio.h>
#include <string.h>

#include "drivers/config_store.h"

namespace setup_portal {
namespace {

constexpr size_t MAX_NETS = 16;
constexpr uint32_t TEST_MS = 20000;
// The phone must have the answer before the radio changes channel, or its
// browser shows an error in place of "look at the display".
constexpr uint32_t TEST_DELAY_MS = 1500;

struct Net {
  char ssid[33];
  int8_t rssi;
};

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
Status g_st = {};  // under g_mux
volatile bool g_running = false;
volatile bool g_stop = false;
const char *volatile g_err = "";

// Task-local from here on.
Net g_nets[MAX_NETS];
size_t g_net_count = 0;
Entry g_entry = {};
config_store::Values g_base = {};  // wiped when the session ends
Check g_check = nullptr;
bool g_test_wanted = false;
uint32_t g_test_at = 0;
WebServer *g_server = nullptr;
// What /state tells the waiting page about the latest attempt.
const char *g_attempt = "none";  // none, testing, failed, keyfailed, ok
// A finished test keeps the setup WiFi up this long, so that the page can
// pick up the good news before the link goes.
constexpr uint32_t LINGER_MS = 3000;

// The page is put together here and sent in one piece. The first m30 build
// sent about a hundred small chunks, and the one reload seen after a failed
// test ended in "connection reset by peer" halfway (2026-12-31).
constexpr size_t PAGE_CAP = 20 * 1024;  // 16 networks with fully escaped names fit
char *g_page = nullptr;                 // PSRAM, for the session
size_t g_page_len = 0;
bool g_page_full = false;

template <typename F>
void update(F f) {
  portENTER_CRITICAL(&g_mux);
  f(g_st);
  portEXIT_CRITICAL(&g_mux);
}

void setState(State st) {
  update([&](Status &s) {
    s.state = st;
    ++s.version;
  });
}

void report(Step step, StepState st, const char *detail) {
  update([&](Status &s) {
    StepStatus &x = s.steps[static_cast<int>(step)];
    x.state = st;
    strlcpy(x.detail, detail, sizeof(x.detail));
    ++s.version;
  });
}

void pump() {
  g_server->handleClient();
  delay(10);
}

// memset on a buffer that is not read again may be optimised away.
void wipe(void *p, size_t n) {
  volatile uint8_t *b = static_cast<volatile uint8_t *>(p);
  while (n-- > 0) {
    *b++ = 0;
  }
}

// No 0/O, 1/l/i: it may have to be typed by hand. 12 characters out of 31
// are 59 bits. Drawn by rejection, so none is likelier than another. Call
// it with the radio on: only then is esp_random() a true random source.
void makePassword(char out[16]) {
  static const char abc[] = "abcdefghjkmnpqrstuvwxyz23456789";
  constexpr uint32_t n = sizeof(abc) - 1;
  static_assert(n == 31, "alphabet");
  size_t w = 0;
  for (int i = 0; i < 12; ++i) {
    if (i == 4 || i == 8) {
      out[w++] = '-';
    }
    uint8_t r;
    do {
      r = static_cast<uint8_t>(esp_random());
    } while (r >= 256 - 256 % n);
    out[w++] = abc[r % n];
  }
  out[w] = '\0';
}

// Strongest first, each name once: a mesh shows up as one network per node.
void scan() {
  g_net_count = 0;
  const int found = WiFi.scanNetworks();
  for (int i = 0; i < found; ++i) {
    const String name = WiFi.SSID(i);
    const int8_t rssi = static_cast<int8_t>(WiFi.RSSI(i));
    if (name.length() == 0 || name.length() > 32) {
      continue;  // hidden; it can be typed in
    }
    size_t at = 0;
    while (at < g_net_count && strcmp(g_nets[at].ssid, name.c_str()) != 0) {
      ++at;
    }
    if (at < g_net_count) {
      if (rssi > g_nets[at].rssi) {
        g_nets[at].rssi = rssi;
      }
      continue;
    }
    if (g_net_count < MAX_NETS) {
      strlcpy(g_nets[g_net_count].ssid, name.c_str(), sizeof(g_nets[0].ssid));
      g_nets[g_net_count++].rssi = rssi;
    }
  }
  WiFi.scanDelete();
  for (size_t i = 1; i < g_net_count; ++i) {
    for (size_t j = i; j > 0 && g_nets[j].rssi > g_nets[j - 1].rssi; --j) {
      const Net t = g_nets[j];
      g_nets[j] = g_nets[j - 1];
      g_nets[j - 1] = t;
    }
  }
}

const char HEAD[] = R"html(<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Display setup</title><style>
*{box-sizing:border-box}body{margin:0;background:#101828;color:#e6edf3;font:16px/1.4 system-ui,sans-serif}
main{max-width:480px;margin:0 auto;padding:24px 20px;display:grid;gap:18px}
h1{font-size:28px;line-height:1.2;font-weight:500;margin:0}p{margin:0}.m{color:#9fb3c8}.b{background:#1a2538;border-radius:8px;padding:12px 16px}
.n{display:flex;align-items:center;gap:14px;min-height:52px;border-bottom:1px solid #3b495c}.n span{flex:1;overflow-wrap:anywhere}.n small{color:#9fb3c8}
.n input{width:22px;height:22px;margin:0;accent-color:#4cc9f0}label.f{display:grid;gap:6px}
.f input{height:52px;width:100%;padding:0 14px;border:1px solid #6b7f96;border-radius:8px;background:#1a2538;color:#e6edf3;font:inherit}
button,a.k{display:flex;align-items:center;justify-content:center;width:100%;height:56px;border:0;border-radius:8px;background:#1f6f8b;color:#fff;font:500 18px system-ui,sans-serif;text-decoration:none}
button.p{background:none;color:#4cc9f0}.e{color:#ff8a87}section{display:grid;gap:18px}[hidden]{display:none!important}
</style></head><body><main>)html";
const char TAIL[] = "</main></body></html>";

const char FORM_1[] = R"html(<form autocomplete="off"><section id="s1">
<p class="m">Step 1 of 2</p><h1>Connect the display to your WiFi</h1><div>)html";
const char FORM_2[] = R"html(<label class="n"><input type="radio" name="net" value="" id="o"><span>Other network</span></label></div>
<label class="f" id="of" hidden>Network name<input name="other" maxlength="32" autocapitalize="none" autocorrect="off" spellcheck="false"></label>
<label class="f">WiFi password<input name="pass" id="pw" type="password" maxlength="63" autocapitalize="none" autocorrect="off" spellcheck="false"></label>
<label class="n"><input type="checkbox" id="sh"><span>Show password</span></label>
<p class="m" id="kp" hidden>Leave the password empty to keep the stored one.</p><p class="m">The display uses 2.4 GHz networks only.</p><p class="e" id="e1" hidden></p><button type="button" id="nx">Next</button></section>
<section id="s2" hidden><p class="m">Step 2 of 2</p><h1>Add your Kraken key</h1>
<p>Paste the API key you made on kraken.com. It needs only these two permissions:</p><p class="b">Query Funds<br>WebSocket interface</p>
<p class="m">Leave trading and withdrawals off. <span id="kn">No key yet? Skip this and add it later.</span></p>
<label class="f">API key<input name="key" id="k1" maxlength="110" autocapitalize="none" autocorrect="off" spellcheck="false"></label>
<label class="f">Private key<input name="secret" id="k2" type="password" maxlength="140" autocapitalize="none" autocorrect="off" spellcheck="false"></label>
<button type="submit">Save and test</button><button type="submit" class="p" id="sk">Skip, show prices only</button>
<p class="e" id="e2" hidden></p><button type="button" class="p" id="bk">Back</button></section></form>
<section id="s3" hidden><h1 id="h3"></h1><p id="t3"></p><p class="m" id="m3"></p><button type="button" class="p" id="ed">Change the WiFi details</button></section><script>)html";
const char SCRIPT[] = R"html(const BADKEY='Kraken did not accept this key. The display says why. Your WiFi is saved.';
const $=i=>document.getElementById(i),r=[...document.querySelectorAll('[name=net]')];
const c=()=>{$('of').hidden=!$('o').checked};if(!r.some(x=>x.checked))r[0].checked=true;r.forEach(x=>x.onchange=c);c();
$('sh').onchange=()=>{$('pw').type=$('sh').checked?'text':'password'};
const show=n=>{for(const i of[1,2,3])$('s'+i).hidden=n!=i;scrollTo(0,0)},err=(i,m)=>{$(i).textContent=m;$(i).hidden=!m};
// The form stays in the page, so a failed test costs no typing.
let run=0;const say=(h,t,m,b)=>{$('h3').textContent=h;$('t3').textContent=t;$('m3').textContent=m;$('ed').hidden=!b};
const get=(u,o)=>{const a=new AbortController,t=setTimeout(()=>a.abort(),4000);return fetch(u,{cache:'no-store',signal:a.signal,...o}).finally(()=>clearTimeout(t))};
const watch=async()=>{const me=++run,t0=Date.now();while(me==run){await new Promise(f=>setTimeout(f,1000));if(me!=run)return;let s='';try{s=await(await get('/state')).text()}catch{}
if(me!=run)return;if(s=='failed'){show(1);err('e1','The display could not connect. Check the network and the password.');return}
if(s=='keyfailed'){show(2);err('e2',BADKEY);return}
if(s=='ok'){say('Connected','The display has what it needs. Look there.','You can close this page.',false);return}
if(Date.now()-t0>30000)$('ed').hidden=false}};
$('nx').onclick=()=>{const l=$('pw').value.length,m=$('o').checked&&!$('of').querySelector('input').value?'Enter the network name.':l&&l<8?'A WiFi password has at least 8 characters.':'';
err('e1',m);if(!m)show(2)};
$('bk').onclick=()=>show(1);$('sk').onclick=()=>{$('k1').value=$('k2').value=''};
$('ed').onclick=()=>{++run;show(1)};
document.querySelector('form').onsubmit=async e=>{e.preventDefault();err('e2','');const b=e.submitter;if(b)b.disabled=true;
try{const a=await get('/save',{method:'POST',body:new URLSearchParams(new FormData(e.target))});const t=await a.text();
if(!a.ok){err('e2',t);return}say('Now look at the display','It is testing your WiFi. The result appears there.','If your phone leaves the setup WiFi now, that is normal.',false);show(3);watch()}
catch{err('e2','The display did not answer. Is your phone still on the setup WiFi?')}finally{if(b)b.disabled=false}};
document.querySelector('form').onkeydown=e=>{if(e.key=='Enter'&&!$('s1').hidden){e.preventDefault();$('nx').click()}};
if(KEEP){$('kp').hidden=false}
if(HAVEKEY){$('kn').textContent='The display has a key. Skip this to keep it.';$('sk').textContent='Skip, keep the stored key'}
if(START==2){show(2);err('e2',BADKEY)}
</script>)html";

// A network's name is chosen by whoever runs it, and it lands in the page
// that takes the Kraken key.
void put(const char *t, size_t n) {
  if (g_page_len + n > PAGE_CAP) {
    g_page_full = true;
    return;
  }
  memcpy(g_page + g_page_len, t, n);
  g_page_len += n;
}

void put(const char *t) { put(t, strlen(t)); }

void putEscaped(const char *t) {
  for (; *t != '\0'; ++t) {
    switch (*t) {
      case '&': put("&amp;"); break;
      case '<': put("&lt;"); break;
      case '>': put("&gt;"); break;
      case '"': put("&quot;"); break;
      case '\'': put("&#39;"); break;
      default: put(t, 1);
    }
  }
}

void reply(int code, const char *text) {
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(code, "text/plain; charset=utf-8", text);
}

// Every name resolves to this device, so requests arrive for all kinds of
// hosts: the phone's own connectivity checks, and any page left open on it.
// Only the device's own address gets the page.
bool ownHost() {
  const String h = g_server->hostHeader();
  return h == "192.168.4.1" || h == "192.168.4.1:80";
}

void redirect() {
  update([](Status &s) { ++s.redirects; });
  g_server->sendHeader("Location", URL);
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send(302, "text/plain", "setup");
}

void onPage() {
  if (!ownHost()) {
    redirect();
    return;
  }
  update([](Status &s) { ++s.pages; });
  g_page_len = 0;
  g_page_full = false;
  put(HEAD);
  put(FORM_1);
  for (size_t i = 0; i < g_net_count; ++i) {
    put("<label class=\"n\"><input type=\"radio\" name=\"net\" value=\"");
    putEscaped(g_nets[i].ssid);
    put(strcmp(g_nets[i].ssid, g_base.wifi_ssid) == 0 ? "\" checked><span>" : "\"><span>");
    putEscaped(g_nets[i].ssid);
    put("</span><small>");
    put(g_nets[i].rssi > -60 ? "strong" : (g_nets[i].rssi > -75 ? "medium" : "weak"));
    put("</small></label>");
  }
  put(FORM_2);
  put(g_base.wifi_pass[0] != '\0' ? "const KEEP=1," : "const KEEP=0,");
  put(g_base.api_key[0] != '\0' ? "HAVEKEY=1," : "HAVEKEY=0,");
  put(status().state == State::KeyFailed ? "START=2;" : "START=1;");
  put(SCRIPT);
  put(TAIL);
  if (g_page_full) {
    reply(500, "The setup page did not fit its buffer.");
    return;
  }
  g_server->sendHeader("Cache-Control", "no-store");
  g_server->send_P(200, "text/html; charset=utf-8", g_page, g_page_len);
}

void onState() {
  if (!ownHost()) {
    redirect();
    return;
  }
  reply(200, g_attempt);
}

void refuse(const char *why) {
  update([](Status &s) { ++s.rejected; });
  reply(400, why);
}

// A key copied on a phone often brings a space or a line break along.
String trimmed(const char *name) {
  String v = g_server->arg(name);
  v.trim();
  return v;
}

bool keyChars(const String &v) {
  for (size_t i = 0; i < v.length(); ++i) {
    const char c = v[i];
    if (!isalnum(static_cast<unsigned char>(c)) && c != '+' && c != '/' && c != '=') {
      return false;
    }
  }
  return true;
}

void onSave() {
  if (!ownHost()) {
    redirect();
    return;
  }
  if (g_test_wanted || status().state == State::Testing) {
    refuse("The display is already testing. Look at the display.");
    return;
  }
  String ssid = g_server->arg("net");
  if (ssid.length() == 0) {
    ssid = g_server->arg("other");
  }
  const String pass = g_server->arg("pass");
  const String key = trimmed("key");
  const String secret = trimmed("secret");
  // Too long is an error, never a truncation (drivers/config_store.h).
  if (ssid.length() == 0 || ssid.length() >= config_store::MAX_SSID) {
    refuse("The network name is missing or too long.");
    return;
  }
  if ((pass.length() > 0 && pass.length() < 8) || pass.length() >= config_store::MAX_PASS) {
    refuse("A WiFi password has 8 to 63 characters.");
    return;
  }
  if ((key.length() == 0) != (secret.length() == 0)) {
    refuse("The API key and the private key belong together. Enter both, or neither.");
    return;
  }
  if (key.length() >= config_store::MAX_API_KEY || secret.length() >= config_store::MAX_API_SECRET || !keyChars(key) ||
      !keyChars(secret)) {
    refuse("This does not look like a Kraken key. Copy it again, without anything around it.");
    return;
  }
  strlcpy(g_entry.ssid, ssid.c_str(), sizeof(g_entry.ssid));
  // No password for the network the device already knows: the stored one.
  const bool keep = pass.length() == 0 && strcmp(g_entry.ssid, g_base.wifi_ssid) == 0;
  strlcpy(g_entry.pass, keep ? g_base.wifi_pass : pass.c_str(), sizeof(g_entry.pass));
  strlcpy(g_entry.key, key.c_str(), sizeof(g_entry.key));
  strlcpy(g_entry.secret, secret.c_str(), sizeof(g_entry.secret));
  const bool has_key = key.length() > 0;
  update([&](Status &s) {
    strlcpy(s.tested_ssid, g_entry.ssid, sizeof(s.tested_ssid));
    s.tested_ip[0] = '\0';
    s.key_entered = has_key;
  });
  g_attempt = "testing";
  reply(200, g_attempt);
  g_test_at = millis() + TEST_DELAY_MS;
  g_test_wanted = true;
}

enum class Test : uint8_t { Ok, Failed, Stopped };

Test testWifi() {
  update([](Status &s) {
    memset(s.steps, 0, sizeof(s.steps));
    s.not_stored = false;
  });
  report(Step::Wifi, StepState::Running, g_entry.ssid);
  setState(State::Testing);
  WiFi.begin(g_entry.ssid, g_entry.pass[0] != '\0' ? g_entry.pass : nullptr);
  const uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < TEST_MS && !g_stop) {
    // Still served: a phone that kept the link may ask again.
    g_server->handleClient();
    delay(10);
  }
  if (WiFi.status() == WL_CONNECTED) {
    const IPAddress ip = WiFi.localIP();
    update([&](Status &s) { snprintf(s.tested_ip, sizeof(s.tested_ip), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]); });
    report(Step::Wifi, StepState::Ok, g_entry.ssid);
    return Test::Ok;
  }
  // Stop trying, or the station keeps scanning and drags the access point
  // from channel to channel with it.
  WiFi.disconnect(false, true);
  return g_stop ? Test::Stopped : Test::Failed;
}

State serve() {
  const uint32_t opened = millis();
  uint32_t deadline_ms = OPEN_MS;
  for (;;) {
    if (g_stop) {
      return State::Off;
    }
    const uint32_t age = millis() - opened;
    if (age >= deadline_ms) {
      return State::TimedOut;
    }
    g_server->handleClient();
    const uint8_t phones = WiFi.softAPgetStationNum();
    update([&](Status &s) {
      if ((s.phones > 0) != (phones > 0)) {
        ++s.version;
      }
      s.phones = phones;
      s.remaining_ms = deadline_ms - age;
      if (s.state == State::Waiting && phones > 0) {
        s.state = State::Joined;
        ++s.version;
      } else if (s.state == State::Joined && phones == 0) {
        s.state = State::Waiting;
        ++s.version;
      }
    });
    if (g_test_wanted && static_cast<int32_t>(millis() - g_test_at) >= 0) {
      g_test_wanted = false;
      const Test r = testWifi();
      Verdict v = Verdict::Ok;
      if (r == Test::Ok && g_check != nullptr) {
        v = g_check(g_entry, &g_base, report, pump);
      }
      wipe(&g_entry, sizeof(g_entry));
      if (r == Test::Ok && v != Verdict::KeyRejected) {
        g_attempt = "ok";
        update([&](Status &s) { s.not_stored = v == Verdict::NotStored; });
        for (const uint32_t t0 = millis(); millis() - t0 < LINGER_MS && !g_stop;) {
          pump();
        }
        return State::Done;
      }
      if (r != Test::Stopped) {
        // The setup WiFi stays open: a phone that kept the link goes on where
        // it was, and one that lost it can join with the same code.
        g_attempt = r == Test::Ok ? "keyfailed" : "failed";
        setState(r == Test::Ok ? State::KeyFailed : State::WifiFailed);
        // Time to correct it, however late in the session it was.
        const uint32_t now = millis() - opened;
        if (deadline_ms < now + 180000) {
          deadline_ms = now + 180000;
        }
      }
    }
    delay(5);
  }
}

State session() {
  // Before the first mode(): decides where the driver keeps its settings.
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  if (!WiFi.mode(WIFI_STA)) {
    g_err = "the radio did not start";
    return State::Off;
  }
  scan();
  char ssid[33];
  char pass[16];
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  snprintf(ssid, sizeof(ssid), "kraken-display-%02X%02X", mac[4], mac[5]);
  makePassword(pass);
  const IPAddress ip(192, 168, 4, 1);
  // Two places: a second one, so that a phone which drops off and returns
  // under a new address is not locked out by its own old entry.
  const bool up = !g_stop && WiFi.softAPConfig(ip, ip, IPAddress(255, 255, 255, 0)) && WiFi.softAP(ssid, pass, 1, 0, 2);
  if (!up) {
    wipe(pass, sizeof(pass));
    if (!g_stop) {
      g_err = "the setup WiFi did not start";
    }
    return State::Off;
  }
  // The modern way to say "captive"; the redirects are for phones that do
  // not ask. Not fatal without it.
  if (!WiFi.AP.enableDhcpCaptivePortal()) {
    Serial.println("  portal: DHCP captive option refused, redirects only");
  }
  DNSServer dns;
  if (!dns.start()) {
    wipe(pass, sizeof(pass));
    g_err = "the name server did not start";
    return State::Off;
  }
  g_page = static_cast<char *>(heap_caps_malloc(PAGE_CAP, MALLOC_CAP_SPIRAM));
  if (g_page == nullptr) {
    dns.stop();
    wipe(pass, sizeof(pass));
    g_err = "no memory for the setup page";
    return State::Off;
  }
  g_attempt = "none";
  WebServer server(80);
  g_server = &server;
  server.on("/", HTTP_GET, onPage);
  server.on("/save", HTTP_POST, onSave);
  server.on("/state", HTTP_GET, onState);
  server.onNotFound(redirect);
  server.begin();
  update([&](Status &s) {
    strlcpy(s.ssid, ssid, sizeof(s.ssid));
    strlcpy(s.password, pass, sizeof(s.password));
    s.networks = static_cast<uint16_t>(g_net_count);
    s.remaining_ms = OPEN_MS;
    s.state = State::Waiting;
    ++s.version;
  });
  wipe(pass, sizeof(pass));
  const State end_state = serve();
  server.stop();
  dns.stop();
  g_server = nullptr;
  heap_caps_free(g_page);
  g_page = nullptr;
  return end_state;
}

void task(void *) {
  const State r = session();
  wipe(&g_entry, sizeof(g_entry));
  wipe(&g_base, sizeof(g_base));
  g_test_wanted = false;
  WiFi.softAPdisconnect(true);
  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);
  WiFi.setAutoReconnect(true);  // the core's default, which net_wifi counts on
  update([&](Status &s) {
    wipe(s.password, sizeof(s.password));
    s.phones = 0;
    s.remaining_ms = 0;
    s.state = r;
    ++s.version;
  });
  g_running = false;
  vTaskDelete(nullptr);
}

}  // namespace

bool begin(const config_store::Values *base, Check check) {
  if (g_running) {
    return false;
  }
  g_running = true;
  g_stop = false;
  g_err = "";
  if (base != nullptr) {
    g_base = *base;
  } else {
    wipe(&g_base, sizeof(g_base));
  }
  g_check = check;
  update([](Status &s) {
    const uint32_t v = s.version;
    s = Status{};
    s.version = v + 1;
    s.state = State::Starting;
  });
  if (xTaskCreatePinnedToCore(task, "setup_portal", 12288, nullptr, 3, nullptr, 0) != pdPASS) {
    g_err = "no memory for the setup task";
    setState(State::Off);
    g_running = false;
    return false;
  }
  return true;
}

void end() { g_stop = true; }
bool running() { return g_running; }

Status status() {
  portENTER_CRITICAL(&g_mux);
  const Status s = g_st;
  portEXIT_CRITICAL(&g_mux);
  return s;
}

const char *lastError() { return g_err; }

}  // namespace setup_portal
