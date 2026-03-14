/*  ╔══════════════════════════════════════════════════════════╗
    ║              LED PONG  –  ESP32 + WS2812B               ║
    ║  Two players join via browser, press HIT to return ball  ║
    ╚══════════════════════════════════════════════════════════╝

    Hardware:
      - WS2812B data line → GPIO 13
      - Default strip length: 30 LEDs  (change NUM_LEDS below)

    Network:
      - ESP32 creates Wi-Fi AP  "LED-Pong" / "pong1234"
      - Open  http://192.168.4.1  in a browser
*/

#include <Arduino.h>
// Prevent RMT driver from conflicting with WiFi on ESP32
#define FASTLED_ESP32_FLASH_LOCK 1
#include <FastLED.h>
#include <WiFi.h>
#include <ArduinoOTA.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>

// ═══════════════════════════════════════════════════════════════
//  CONFIG
// ═══════════════════════════════════════════════════════════════

#define LED_PIN       13
#define NUM_LEDS      90
#define COLOR_ORDER   GRB
#define LED_TYPE      WS2812B
#define BRIGHTNESS    255        // 0-255

#define WIFI_SSID     "Roborregos"
#define WIFI_PASS     "RoBorregos2025"

// Game tuning
#define MAX_SCORE       7
#define INIT_SPEED      1.5f     // LEDs per frame at game start
#define SPEED_STEP      0.1f     // added each rally
#define MAX_SPEED       5.0f
#define FRAME_MS          50UL   // game tick (20 fps)
#define COUNTDOWN_MS     1000UL  // each countdown digit
#define PAUSE_MS         2500UL  // pause after a point is scored

// ═══════════════════════════════════════════════════════════════
//  HTML  (embedded so no SPIFFS needed)
// ═══════════════════════════════════════════════════════════════

static const char HTML[] PROGMEM = R"rawhtml(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1,user-scalable=no">
<title>LED Pong</title>
<style>
*{box-sizing:border-box;margin:0;padding:0}
body{background:#070710;color:#eee;font-family:system-ui,sans-serif;
     display:flex;flex-direction:column;align-items:center;
     min-height:100vh;padding:16px 12px;-webkit-tap-highlight-color:transparent}
h1{font-size:1.5rem;letter-spacing:.35em;color:#7df;margin:10px 0 4px;font-weight:900}
#status{font-size:.82rem;color:#888;min-height:1.1em;margin-bottom:10px;text-align:center}
/* ── Score ── */
#scoreboard{display:flex;align-items:center;gap:18px;margin:6px 0 10px}
.sc{font-size:3rem;font-weight:900;width:56px;text-align:center;transition:transform .1s}
.sc.pop{transform:scale(1.35)}
#sc1{color:#4af}#sc2{color:#f64}
.sdiv{color:#444;font-size:1.8rem}
/* ── LED field ── */
#field{display:flex;width:100%;max-width:380px;height:20px;
       background:#0d0d0d;border-radius:10px;overflow:hidden;padding:2px 3px;gap:1px;
       margin-bottom:8px}
.led{flex:1;border-radius:2px;background:#0d0d0d;transition:background 50ms}
/* ── Message ── */
#msg{min-height:1.3em;font-size:1rem;color:#fd0;text-align:center;margin:4px 0}
/* ── Join area ── */
#joinArea{display:flex;gap:12px;margin:8px 0}
.jBtn{padding:11px 26px;border:none;border-radius:10px;font-size:.95rem;
      font-weight:700;cursor:pointer;transition:opacity .15s}
.jBtn:active{opacity:.6}
#j1{background:#4af;color:#000}
#j2{background:#f64;color:#000}
/* ── HIT button ── */
#hitWrap{flex:1;display:flex;align-items:center;justify-content:center;
         width:100%;max-width:420px;padding:12px 0}
#hitBtn{display:none;width:100%;height:200px;border:none;border-radius:22px;
        font-size:3rem;font-weight:900;letter-spacing:.05em;cursor:pointer;
        transition:filter .08s,transform .08s}
#hitBtn.p1{background:linear-gradient(145deg,#1560c0,#4af);color:#fff;
           box-shadow:0 6px 28px #4af5}
#hitBtn.p2{background:linear-gradient(145deg,#b02010,#f64);color:#fff;
           box-shadow:0 6px 28px #f645}
#hitBtn:active,#hitBtn.flash{filter:brightness(1.6);transform:scale(.96)}
#hitBtn.pulse{animation:pulse .35s ease-in-out infinite alternate}
@keyframes pulse{from{filter:brightness(1);transform:scale(1)}to{filter:brightness(1.7);transform:scale(1.04)}}
/* ── Waiting hint ── */
#hint{text-align:center;color:#444;line-height:1.8;font-size:.88rem;margin-top:20px}
/* ── Restart ── */
#restartBtn{display:none;margin-top:16px;padding:12px 32px;border:none;border-radius:10px;
            background:#4af;color:#000;font-size:1rem;font-weight:700;cursor:pointer}
#restartBtn:active{opacity:.7}
</style>
</head>
<body>
<h1>LED PONG</h1>
<div id="status">Connecting…</div>

<div id="scoreboard">
  <div class="sc" id="sc1">0</div>
  <div class="sdiv">:</div>
  <div class="sc" id="sc2">0</div>
</div>

<div id="field"></div>
<div id="msg"></div>

<div id="joinArea">
  <button class="jBtn" id="j1" onclick="join(1)">▶ Join P1</button>
  <button class="jBtn" id="j2" onclick="join(2)">Join P2 ◀</button>
</div>

<div id="hitWrap">
  <button id="hitBtn" id="hitBtn">HIT!</button>
</div>

<div id="hint">Open this page on two devices.<br>Each player picks a side and presses HIT to return the ball.</div>
<button id="restartBtn" onclick="restart()">Play Again</button>

<script>
// Build LED elements
const field = document.getElementById('field');
const ledEls = [];
for (let i = 0; i < 90; i++) {
  const d = document.createElement('div');
  d.className = 'led';
  field.appendChild(d);
  ledEls.push(d);
}

let ws, role = 0, lastPhase = '';
const statusEl  = document.getElementById('status');
const msgEl     = document.getElementById('msg');
const j1El      = document.getElementById('j1');
const j2El      = document.getElementById('j2');
const hitBtn    = document.getElementById('hitBtn');
const joinArea  = document.getElementById('joinArea');
const hintEl    = document.getElementById('hint');
const restartEl = document.getElementById('restartBtn');
const sc1El     = document.getElementById('sc1');
const sc2El     = document.getElementById('sc2');

function connect() {
  ws = new WebSocket('ws://' + location.host + '/ws');
  ws.onopen  = () => statusEl.textContent = 'Connected ✓';
  ws.onclose = () => { statusEl.textContent = 'Disconnected – reconnecting…'; setTimeout(connect, 2000); };
  ws.onerror = () => ws.close();
  ws.onmessage = e => {
    let s;
    try { s = JSON.parse(e.data); } catch { return; }
    if (s.t === 'assign') { role = s.role; return; }
    if (s.t === 'state')  render(s);
  };
}
connect();

function send(msg) { if (ws && ws.readyState === 1) ws.send(msg); }
function join(n)   { send('JOIN' + n); }
function hit()     { send('HIT'); flashBtn(); }
function restart() { send('RESTART'); }

// Prevent ghost clicks on mobile
// touchstart: e.preventDefault() stops the ghost 'click' that fires 300ms later
hitBtn.addEventListener('touchstart', e => { e.preventDefault(); hit(); flashBtn(); }, { passive: false });
// click: catches desktop mice and browsers where touchstart doesn't fire
hitBtn.addEventListener('click', () => { hit(); flashBtn(); });

function flashBtn() {
  hitBtn.classList.add('flash');
  setTimeout(() => hitBtn.classList.remove('flash'), 130);
}

function popScore(el) {
  el.classList.add('pop');
  setTimeout(() => el.classList.remove('pop'), 250);
}

const PHASES = {
  waiting   : 'Waiting for players…',
  countdown : 'Get ready!',
  playing   : 'Playing',
  pause     : 'Point!',
  gameover  : 'Game Over',
};

function render(s) {
  const N  = ledEls.length;
  const ph = s.phase || 'waiting';

  // ── Scores ──
  if (sc1El.textContent != s.p1) { sc1El.textContent = s.p1; popScore(sc1El); }
  if (sc2El.textContent != s.p2) { sc2El.textContent = s.p2; popScore(sc2El); }

  // ── Status ──
  let stTxt = PHASES[ph] || ph;
  if (ph === 'countdown') stTxt += '  ' + s.cd + '…';
  statusEl.textContent = stTxt;

  // ── Message ──
  if (ph === 'gameover') {
    msgEl.textContent = s.winner === role
      ? '🏆 You Win!'
      : s.winner === 0 ? 'Game Over' : `Player ${s.winner} wins!`;
  } else if (ph === 'pause') {
    msgEl.textContent = s.scorer === role ? '✅ Your point!' : '❌ Opponent scored';
  } else {
    msgEl.textContent = '';
  }

  // ── Join buttons ──
  const inGame = (role !== 0);
  joinArea.style.display = (!inGame || ph === 'waiting') ? 'flex' : 'none';
  j1El.disabled = s.p1on || inGame;
  j2El.disabled = s.p2on || inGame;
  j1El.style.opacity = j1El.disabled ? '0.3' : '1';
  j2El.style.opacity = j2El.disabled ? '0.3' : '1';

  // ── HIT button ──
  const showHit = inGame && (ph === 'playing' || ph === 'countdown' || ph === 'pause');
  hitBtn.style.display = showHit ? 'block' : 'none';
  if (showHit) {
    const inZone = (role === 1 && s.p1act) || (role === 2 && s.p2act);
    hitBtn.className = (role === 1 ? 'p1' : 'p2') + (inZone ? ' pulse' : '');
  }

  // ── Hint / Restart ──
  hintEl.style.display    = (ph === 'waiting' && !inGame) ? 'block' : 'none';
  restartEl.style.display = (ph === 'gameover') ? 'block' : 'none';

  // ── LED field visualisation ──
  const ball    = s.ball ?? (N / 2);
  const ballIdx = Math.round(Math.min(Math.max(ball, 0), N - 1));
  const velDir  = (s.vel ?? 0) >= 0 ? -1 : 1;  // trail is behind the ball

  for (let i = 0; i < N; i++) {
    let c = '#0d0d0d';
    if (i === ballIdx) {
      c = 'rgb(255,255,255)';
    } else if (i === ballIdx + velDir) {
      c = 'rgb(110,110,110)';
    } else if (i === ballIdx + velDir * 2) {
      c = 'rgb(40,40,40)';
    } else if (i < 3) {
      c = s.p1act ? 'rgb(70,170,255)' : 'rgb(10,30,65)';
    } else if (i >= N - 3) {
      c = s.p2act ? 'rgb(255,95,35)'  : 'rgb(65,16,8)';
    }
    ledEls[i].style.background = c;
  }
}
</script>
</body>
</html>
)rawhtml";

// ═══════════════════════════════════════════════════════════════
//  HARDWARE
// ═══════════════════════════════════════════════════════════════

CRGB leds[NUM_LEDS];

// ═══════════════════════════════════════════════════════════════
//  SERVER
// ═══════════════════════════════════════════════════════════════

AsyncWebServer httpSrv(80);
AsyncWebSocket wsSrv("/ws");

// ═══════════════════════════════════════════════════════════════
//  GAME STATE
// ═══════════════════════════════════════════════════════════════

enum Phase : uint8_t { PH_WAIT, PH_COUNTDOWN, PH_PLAY, PH_PAUSE, PH_OVER };

static Phase         gPhase      = PH_WAIT;
static float         gBall       = NUM_LEDS / 2.0f;
static float         gVel        = 0.0f;
static float         gSpeed      = INIT_SPEED;
static int           gP1Score    = 0;
static int           gP2Score    = 0;
static int           gCD         = 3;
static int           gWinner     = 0;
static int           gScorer     = 0;   // who scored last point

static uint32_t      gP1Id       = 0,   gP2Id    = 0;
static bool          gP1On       = false, gP2On   = false;

// True while ball is in a player's hit zone — set each frame, no timer needed
static bool          gP1Act      = false, gP2Act  = false;

static unsigned long gPhaseEnd   = 0;
static unsigned long gLastFrame  = 0;

// Flags set by WS ISR-like callback, consumed in loop()
static volatile bool gHitP1      = false;
static volatile bool gHitP2      = false;
static volatile bool gRestartReq = false;

// ═══════════════════════════════════════════════════════════════
//  HELPERS
// ═══════════════════════════════════════════════════════════════

static const char* phaseName(Phase p) {
    switch (p) {
        case PH_WAIT:      return "waiting";
        case PH_COUNTDOWN: return "countdown";
        case PH_PLAY:      return "playing";
        case PH_PAUSE:     return "pause";
        case PH_OVER:      return "gameover";
    }
    return "waiting";
}

// Build JSON state string (no ArduinoJson needed)
static String buildStateJson() {
    char buf[256];
    snprintf(buf, sizeof(buf),
        "{\"t\":\"state\","
        "\"phase\":\"%s\","
        "\"ball\":%.2f,\"vel\":%.3f,"
        "\"p1\":%d,\"p2\":%d,"
        "\"p1on\":%s,\"p2on\":%s,"
        "\"p1act\":%s,\"p2act\":%s,"
        "\"cd\":%d,\"winner\":%d,\"scorer\":%d}",
        phaseName(gPhase),
        gBall, gVel,
        gP1Score, gP2Score,
        gP1On ? "true" : "false",
        gP2On ? "true" : "false",
        gP1Act ? "true" : "false",
        gP2Act ? "true" : "false",
        gCD, gWinner, gScorer);
    return String(buf);
}

static void broadcastState() {
    String json = buildStateJson();
    wsSrv.textAll(json);
}

static void sendAssign(AsyncWebSocketClient* client, int role) {
    char buf[32];
    snprintf(buf, sizeof(buf), "{\"t\":\"assign\",\"role\":%d}", role);
    client->text(buf);
}

// ═══════════════════════════════════════════════════════════════
//  GAME LOGIC
// ═══════════════════════════════════════════════════════════════

static void resetGame() {
    gPhase    = PH_WAIT;
    gBall     = NUM_LEDS / 2.0f;
    gVel      = 0.0f;
    gSpeed    = INIT_SPEED;
    gP1Score  = 0;
    gP2Score  = 0;
    gWinner   = 0;
    gScorer   = 0;
    gP1Act    = false;
    gP2Act    = false;
    gCD       = 3;
}

static void startCountdown() {
    gPhase    = PH_COUNTDOWN;
    gCD       = 3;
    gBall     = NUM_LEDS / 2.0f;
    gVel      = 0.0f;
    gP1Act    = false;
    gP2Act    = false;
    gPhaseEnd = millis() + COUNTDOWN_MS;
    broadcastState();
}

static void startPlaying() {
    gPhase = PH_PLAY;
    // Serve toward a random player
    gVel   = (random(2) == 0) ? gSpeed : -gSpeed;
    broadcastState();
}

static void scorePoint(int scorer) {
    gScorer = scorer;
    if (scorer == 1) gP1Score++;
    else             gP2Score++;

    gP1Act = gP2Act = false;

    if (gP1Score >= MAX_SCORE) {
        gWinner = 1; gPhase = PH_OVER;
    } else if (gP2Score >= MAX_SCORE) {
        gWinner = 2; gPhase = PH_OVER;
    } else {
        gPhase    = PH_PAUSE;
        gPhaseEnd = millis() + PAUSE_MS;
    }
    broadcastState();
}

static void tryStartGame() {
    if (gP1On && gP2On && gPhase == PH_WAIT) {
        startCountdown();
    }
}

// ═══════════════════════════════════════════════════════════════
//  GAME UPDATE  (called every FRAME_MS)
// ═══════════════════════════════════════════════════════════════

static void updateGame() {
    unsigned long now = millis();
    if (now - gLastFrame < FRAME_MS) return;
    gLastFrame = now;

    // Consume hit flags
    bool h1 = gHitP1; gHitP1 = false;
    bool h2 = gHitP2; gHitP2 = false;
    bool rs = gRestartReq; gRestartReq = false;

    if (rs && gPhase == PH_OVER) {
        resetGame();
        tryStartGame();
        return;
    }

    switch (gPhase) {

        case PH_WAIT:
            // Idle – nothing to do
            break;

        case PH_COUNTDOWN:
            if (now >= gPhaseEnd) {
                gCD--;
                if (gCD <= 0) {
                    startPlaying();
                } else {
                    gPhaseEnd = now + COUNTDOWN_MS;
                    broadcastState();
                }
            }
            break;

        case PH_PLAY: {
            gBall += gVel;

            // Zone flags — true while ball is within HIT_ZONE LEDs of each wall
            // and moving toward that wall. Used for LED + UI highlight.
            const int HZ = 5;
            gP1Act = (gVel < 0.0f && gBall <= HZ);
            gP2Act = (gVel > 0.0f && gBall >= NUM_LEDS - 1 - HZ);

            // ── P1 wall ──
            if (gVel < 0.0f) {
                if (h1 && gP1Act) {
                    // Player hit the ball while it was in their zone
                    gBall  = (float)HZ;      // snap clear of wall
                    gSpeed = fminf(gSpeed + SPEED_STEP, MAX_SPEED);
                    gVel   = gSpeed;
                    gP1Act = false;
                } else if (gBall <= 0.0f) {
                    scorePoint(2);
                    return;
                }
            }

            // ── P2 wall ──
            if (gVel > 0.0f) {
                if (h2 && gP2Act) {
                    gBall  = (float)(NUM_LEDS - 1 - HZ);
                    gSpeed = fminf(gSpeed + SPEED_STEP, MAX_SPEED);
                    gVel   = -gSpeed;
                    gP2Act = false;
                } else if (gBall >= (float)(NUM_LEDS - 1)) {
                    scorePoint(1);
                    return;
                }
            }

            broadcastState();
            break;
        }

        case PH_PAUSE:
            if (now >= gPhaseEnd) {
                gSpeed = INIT_SPEED;         // reset speed for new rally
                startCountdown();
            }
            break;

        case PH_OVER:
            // Wait for RESTART command
            break;
    }
}

// ═══════════════════════════════════════════════════════════════
//  LED RENDERING
// ═══════════════════════════════════════════════════════════════

static void renderLEDs() {
    // Throttle to FRAME_MS — FastLED.show() blocks ~1ms and starves the WiFi stack
    static unsigned long lastRender = 0;
    unsigned long now = millis();
    if (now - lastRender < FRAME_MS) return;
    lastRender = now;

    FastLED.clear();

    // Zone base colors
    CRGB p1Color = gP1Act ? CRGB(60, 160, 255) : CRGB(8,  24, 60);
    CRGB p2Color = gP2Act ? CRGB(255, 85,  20) : CRGB(55, 12,  6);

    for (int i = 0; i < 3; i++) {
        leds[i]              = p1Color;
        leds[NUM_LEDS-1 - i] = p2Color;
    }

    // Ball + trail (only when game is active)
    if (gPhase == PH_PLAY || gPhase == PH_PAUSE || gPhase == PH_COUNTDOWN) {
        int b = (int)constrain(gBall, 0, NUM_LEDS - 1);
        int td = (gVel >= 0.0f) ? -1 : 1;  // trail direction (behind ball)

        int t1 = b + td;
        int t2 = b + td * 2;
        if (t1 >= 0 && t1 < NUM_LEDS) leds[t1] = CRGB(90, 90, 90);
        if (t2 >= 0 && t2 < NUM_LEDS) leds[t2] = CRGB(30, 30, 30);
        leds[b] = CRGB::White;
    }

    // Idle / game-over: breathing blue effect
    if (gPhase == PH_WAIT || gPhase == PH_OVER) {
        uint8_t br = (uint8_t)(128 + 127 * sinf(millis() / 800.0f));
        for (int i = 0; i < NUM_LEDS; i++) {
            leds[i] = CRGB(0, 0, br / 8);
        }
        // Winner flash
        if (gPhase == PH_OVER) {
            CRGB wc = (gWinner == 1) ? CRGB(60, 160, 255) : CRGB(255, 85, 20);
            for (int i = 0; i < NUM_LEDS; i++) leds[i] = wc;
            // Strobe
            if ((millis() / 250) % 2 == 0) FastLED.clear();
        }
    }

    // Countdown pulse
    if (gPhase == PH_COUNTDOWN) {
        // Show which digit we're on with filled LEDs
        int filled = (gCD * NUM_LEDS) / 3;
        CRGB cdColor = CRGB(0, 200, 100);
        for (int i = 0; i < filled && i < NUM_LEDS; i++) leds[i] = cdColor;
    }

    FastLED.show();
}

// ═══════════════════════════════════════════════════════════════
//  WEBSOCKET EVENT HANDLER
// ═══════════════════════════════════════════════════════════════

static void onWsEvent(AsyncWebSocket* server,
                      AsyncWebSocketClient* client,
                      AwsEventType type,
                      void* arg, uint8_t* data, size_t len)
{
    if (type == WS_EVT_CONNECT) {
        Serial.printf("[WS] Client #%u connected\n", client->id());
        // Send current state to new client
        client->text(buildStateJson());

    } else if (type == WS_EVT_DISCONNECT) {
        Serial.printf("[WS] Client #%u disconnected\n", client->id());
        bool changed = false;
        if (client->id() == gP1Id) {
            gP1On = false; gP1Id = 0; gP1Act = false; changed = true;
        }
        if (client->id() == gP2Id) {
            gP2On = false; gP2Id = 0; gP2Act = false; changed = true;
        }
        if (changed) {
            // If a player leaves mid-game, go back to waiting
            if (gPhase != PH_WAIT && gPhase != PH_OVER) {
                resetGame();
            }
            broadcastState();
        }

    } else if (type == WS_EVT_DATA) {
        AwsFrameInfo* info = (AwsFrameInfo*)arg;
        if (info->final && info->index == 0 && info->len == len) {
            data[len] = '\0';
            String msg = (char*)data;
            uint32_t cid = client->id();

            if (msg == "JOIN1") {
                if (!gP1On && (gPhase == PH_WAIT || gPhase == PH_OVER)) {
                    // Free the slot if same device re-joins
                    if (cid == gP2Id) { gP2On = false; gP2Id = 0; }
                    gP1Id = cid;
                    gP1On = true;
                    sendAssign(client, 1);
                    Serial.println("[GAME] P1 joined");
                    tryStartGame();
                    broadcastState();
                }
            } else if (msg == "JOIN2") {
                if (!gP2On && (gPhase == PH_WAIT || gPhase == PH_OVER)) {
                    if (cid == gP1Id) { gP1On = false; gP1Id = 0; }
                    gP2Id = cid;
                    gP2On = true;
                    sendAssign(client, 2);
                    Serial.println("[GAME] P2 joined");
                    tryStartGame();
                    broadcastState();
                }
            } else if (msg == "HIT") {
                if      (cid == gP1Id) gHitP1 = true;
                else if (cid == gP2Id) gHitP2 = true;
            } else if (msg == "RESTART") {
                gRestartReq = true;
            }
        }
    }
}

// ═══════════════════════════════════════════════════════════════
//  SETUP
// ═══════════════════════════════════════════════════════════════

void setup() {
    Serial.begin(115200);
    Serial.println("\n=== LED Pong ===");

    // FastLED
    FastLED.addLeds<LED_TYPE, LED_PIN, COLOR_ORDER>(leds, NUM_LEDS)
           .setCorrection(TypicalLEDStrip);
    FastLED.setBrightness(BRIGHTNESS);

    // Startup LED test: R → G → B → off  (proves strip + wiring is working)
    fill_solid(leds, NUM_LEDS, CRGB::Red);   FastLED.show(); delay(300);
    fill_solid(leds, NUM_LEDS, CRGB::Green); FastLED.show(); delay(300);
    fill_solid(leds, NUM_LEDS, CRGB::Blue);  FastLED.show(); delay(300);
    FastLED.clear(true);

    // Wi-Fi – connect to existing network
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.print("[WiFi] Connecting to " WIFI_SSID);
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print('.');
    }
    Serial.println();
    Serial.print("[WiFi] IP: ");
    Serial.println(WiFi.localIP());

    // OTA
    ArduinoOTA.setHostname("led-pong");
    ArduinoOTA.setPassword("otapong");
    ArduinoOTA.onStart([]() {
        FastLED.clear(true);   // turn off LEDs during flash
        Serial.println("[OTA] Starting update…");
    });
    ArduinoOTA.onEnd([]()   { Serial.println("\n[OTA] Done"); });
    ArduinoOTA.onError([](ota_error_t e) {
        Serial.printf("[OTA] Error #%u\n", e);
    });
    ArduinoOTA.begin();
    Serial.println("[OTA] Ready  (hostname: led-pong)");

    // WebSocket
    wsSrv.onEvent(onWsEvent);
    httpSrv.addHandler(&wsSrv);

    // Serve HTML
    httpSrv.on("/", HTTP_GET, [](AsyncWebServerRequest* req) {
        req->send_P(200, "text/html", HTML);
    });

    httpSrv.begin();
    Serial.println("[HTTP] Server started on port 80");

    randomSeed(esp_random());
    gLastFrame = millis();
}

// ═══════════════════════════════════════════════════════════════
//  LOOP
// ═══════════════════════════════════════════════════════════════

void loop() {
    ArduinoOTA.handle();
    wsSrv.cleanupClients();   // remove stale connections
    updateGame();
    renderLEDs();
}
