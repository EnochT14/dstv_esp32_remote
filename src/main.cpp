/*
  ESP32 DStv UART Exploitation Console
  Enhanced with boot interrupt, break signal, and macro support

  Wiring:
    ESP32 GND    -> TP_RGND
    ESP32 GPIO16 -> TP_TXD  (decoder TX -> ESP32 RX)
    ESP32 GPIO17 -> TP_RX_D (decoder RX <- ESP32 TX)
    DO NOT connect TP_RPOWER

  Open http://<esp32-ip>/ in your browser to see the console.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <vector>
#include <map>

// === WiFi Config ===
const char* ssid = "";
const char* password = "";

WebServer server(80);

// === UART Config ===
#define UART_RX_PIN 16
#define UART_TX_PIN 17
#define UART_BAUD 115200

// Ring buffer for UART data
#define BUFFER_SIZE 16384
char ringBuffer[BUFFER_SIZE];
volatile int head = 0;
volatile int tail = 0;

// Boot interrupt state
volatile bool bootInterruptMode = false;
volatile unsigned long bootInterruptStart = 0;
#define BOOT_INTERRUPT_DURATION 10000 // 10 seconds of rapid-fire during boot

// Break signal pin (use GPIO18 for break - actually we'll do it via serial)
#define BREAK_PIN 18

// Track last client connection for SSE
static WiFiClient sseClient;

// === Command Macros ===
struct Macro {
  String name;
  std::vector<String> commands;
};

std::map<String, Macro> macros;

void initMacros() {
  // PBL boot interrupt sequence
  macros["pbl_interrupt"] = {"PBL Boot Interrupt", {"\x03", "\x03", "\x03", "\x03", "\x03", "\x03", "\x03", "\x03", "\r\n", "help\r\n", "printenv\r\n"}};
  
  // Break signal macro
  macros["break_signal"] = {"UART Break Signal", {"\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"}};

  // Post-exploit: get root shell
  macros["root_shell"] = {"Get Root Shell", {"\r\n", "id\r\n", "cat /etc/passwd\r\n", "ls -la /\r\n", "mount\r\n", "ps\r\n"}};

  // Post-exploit: network setup
  macros["network_setup"] = {"Enable Network", {"ifconfig eth0 up\r\n", "udhcpc -i eth0\r\n", "ifconfig\r\n"}};

  // Post-exploit: dump system
  macros["dump_system"] = {"Dump System Info", {"cat /proc/cpuinfo\r\n", "cat /proc/version\r\n", "cat /proc/mtd\r\n", "df -h\r\n", "free\r\n", "ls -la /apps\r\n"}};

  // FIFO injection attempt
  macros["fifo_inject"] = {"FIFO Injection", {"echo reboot > /tmp/myfifoRequest\r\n", "echo \"id > /tmp/out.txt\" > /tmp/myfifoRequest\r\n"}};

  // PBL debug probe - tries multiple baud rates and debug characters after break
  macros["pbl_probe"] = {"PBL Debug Probe", {}};

  // Hardware break - true UART break signal
  macros["hard_break"] = {"Hardware Break", {}};
}

// === HTML Page ===
const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
*{margin:0;padding:0;box-sizing:border-box}
body{background:#0d1117;color:#c9d1d9;font-family:'Courier New',monospace;padding:10px}
h2{color:#58a6ff;margin-bottom:4px;font-size:16px}
.subtitle{color:#8b949e;font-size:11px;margin-bottom:8px}
#output{background:#161b22;border:1px solid #30363d;border-radius:6px;padding:10px;height:55vh;overflow-y:auto;font-size:12px;line-height:1.5;white-space:pre-wrap;word-break:break-all;margin-bottom:8px}
#output .prompt{color:#7ee787}
#output .info{color:#8b949e}
#output .error{color:#f85149}
#output .input-line{color:#d2a8ff}
#output .success{color:#7ee787;font-weight:bold}
#output .highlight{background:#1f2937;color:#fbbf24}
.input-row{display:flex;gap:6px;margin-bottom:6px}
#input{flex:1;background:#161b22;border:1px solid #30363d;border-radius:6px;padding:8px 10px;color:#c9d1d9;font-family:'Courier New',monospace;font-size:13px;outline:none}
#input:focus{border-color:#58a6ff}
#send-btn{background:#238636;border:none;border-radius:6px;padding:8px 16px;color:#fff;font-weight:bold;cursor:pointer;font-size:13px}
#send-btn:active{background:#2ea043}
#status{color:#8b949e;font-size:11px;margin-bottom:6px}
.toolbar{display:flex;gap:4px;flex-wrap:wrap;margin-bottom:6px;padding:6px;background:#161b22;border-radius:6px;border:1px solid #30363d}
.toolbar .group{display:flex;gap:3px;align-items:center;margin-right:8px}
.toolbar .group-label{color:#8b949e;font-size:10px;margin-right:4px}
.toolbar button{background:#21262d;border:1px solid #30363d;border-radius:4px;padding:4px 8px;color:#c9d1d9;cursor:pointer;font-size:11px;white-space:nowrap}
.toolbar button:active{background:#30363d}
.toolbar button.danger{color:#f85149;border-color:#f85149}
.toolbar button.primary{color:#58a6ff;border-color:#58a6ff}
.toolbar button.success{color:#7ee787;border-color:#7ee787}
.toolbar button.warning{color:#d29922;border-color:#d29922}
.toolbar button.boot{background:#1f2937;color:#fbbf24;border-color:#fbbf24;font-weight:bold}
.macro-bar{display:flex;gap:4px;flex-wrap:wrap;margin-bottom:6px;padding:4px 6px;background:#0d1117;border-radius:4px}
.macro-bar button{background:#1f2937;border:1px solid #30363d;border-radius:3px;padding:3px 8px;color:#c9d1d9;cursor:pointer;font-size:10px}
.macro-bar button:active{background:#30363d}
#status-bar{display:flex;gap:12px;padding:4px 6px;font-size:10px;color:#8b949e}
#status-bar .online{color:#7ee787}
#status-bar .offline{color:#f85149}
#status-bar .active{color:#fbbf24}
</style>
</head>
<body>
<h2>DStv 4S Exploitation Console</h2>
<div class="subtitle">STxH205 | PBL 2013.2.2 | UART @ <span id="baud-display">115200</span> baud</div>

<div class="toolbar" id="toolbar">
  <div class="group">
    <span class="group-label">Boot</span>
    <button class="boot" id="btn-boot-interrupt" onclick="toggleBootInterrupt()">Boot Int</button>
    <button class="danger" onclick="sendHardBreak()">HW BREAK</button>
    <button class="warning" onclick="sendPblProbe()">PBL Probe</button>
    <button onclick="sendCmd('\x03')">^C</button>
    <button onclick="sendCmd('\x04')">^D</button>
    <button onclick="sendCmd(' ')">Spc</button>
    <button onclick="sendCmd('\n')">Ret</button>
  </div>
  <div class="group">
    <span class="group-label">Console</span>
    <button onclick="clearOutput()">Clear</button>
    <button onclick="downloadLog()">Download Log</button>
    <button onclick="toggleAutoScroll()" id="btn-autoscroll">AutoScroll ON</button>
  </div>
  <div class="group">
    <span class="group-label">Baud</span>
    <select id="baud" onchange="changeBaud(this.value)" style="background:#21262d;border:1px solid #30363d;border-radius:3px;color:#c9d1d9;font-size:11px;padding:3px">
      <option value="115200">115200</option>
      <option value="57600">57600</option>
      <option value="38400">38400</option>
      <option value="19200">19200</option>
      <option value="9600">9600</option>
      <option value="4800">4800</option>
    </select>
  </div>
</div>

<div class="macro-bar" id="macro-bar">
  <span style="color:#8b949e;font-size:10px;margin-right:4px">Macros:</span>
  <button onclick="runMacro('pbl_interrupt')">PBL Int</button>
  <button onclick="runMacro('pbl_probe')">PBL Probe</button>
  <button onclick="runMacro('hard_break')">HW Break</button>
  <button onclick="runMacro('root_shell')">Shell</button>
  <button onclick="runMacro('network_setup')">Net</button>
  <button onclick="runMacro('dump_system')">Dump</button>
  <button onclick="runMacro('fifo_inject')">FIFO</button>
</div>

<div id="output"><span class="info">Waiting for boot output...</span></div>
<div class="input-row">
  <input type="text" id="input" placeholder="Type command here..." autofocus>
  <button id="send-btn">Send</button>
</div>
<div id="status-bar">
  <span id="conn-status" class="offline">Disconnected</span>
  <span id="boot-mode-status"></span>
  <span id="baud-status">115200 baud</span>
  <span id="rx-counter">RX: 0</span>
</div>
<script>
const output = document.getElementById('output');
const input = document.getElementById('input');
let autoScroll = true;
let logBuffer = [];
let rxCount = 0;

const evtSource = new EventSource('/stream');
evtSource.onmessage = function(e) {
  const data = e.data;
  const pre = output;
  const wasAtBottom = autoScroll && (pre.scrollHeight - pre.scrollTop < 50);
  
  if (data.startsWith('__STATUS__:')) {
    const parts = data.slice(10).split('|');
    document.getElementById('conn-status').textContent = parts[0] || 'Connected';
    document.getElementById('conn-status').className = parts.length > 1 ? 'active' : 'online';
    if (parts.length > 1) {
      document.getElementById('boot-mode-status').textContent = 'Boot Interrupt: ACTIVE';
      document.getElementById('boot-mode-status').className = 'active';
      document.getElementById('btn-boot-interrupt').textContent = 'STOP Boot Interrupt';
    } else {
      document.getElementById('boot-mode-status').textContent = '';
      document.getElementById('btn-boot-interrupt').textContent = 'Boot Interrupt';
    }
    return;
  }
  
  rxCount++;
  document.getElementById('rx-counter').textContent = 'RX: ' + rxCount;
  
  const escaped = data.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;');
  logBuffer.push(data);
  if (logBuffer.length > 50000) logBuffer.shift();
  
  // Colorize some patterns
  let colored = escaped;
  if (data.includes('login:') || data.includes('root@') || data.includes('#')) {
    colored = '<span class="prompt">' + escaped + '</span>';
  } else if (data.includes('error') || data.includes('ERROR') || data.includes('FAIL')) {
    colored = '<span class="error">' + escaped + '</span>';
  } else if (data.includes('PBL>') || data.includes('STB>')) {
    colored = '<span class="success">' + escaped + '</span>';
  }
  
  pre.innerHTML += colored + '\n';
  if (wasAtBottom) pre.scrollTop = pre.scrollHeight;
};

evtSource.onerror = function() {
  document.getElementById('conn-status').textContent = 'Reconnecting...';
  document.getElementById('conn-status').className = 'offline';
};

function sendCmd(cmd) {
  fetch('/cmd', { method:'POST', headers:{'Content-Type':'text/plain'}, body:cmd });
  // Show sent data locally
  const escaped = cmd.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
                     .replace(/\n/g,'\\n').replace(/\r/g,'\\r').replace(/\x00/g,'[NULL]')
                     .replace(/\x03/g,'[^C]').replace(/\x04/g,'[^D]');
  // Only show if printable-ish
  if (cmd.length > 0) {
    const pre = output;
    pre.innerHTML += '<span class="input-line">&gt; ' + escaped + '</span>\n';
    if (autoScroll) pre.scrollTop = pre.scrollHeight;
  }
}

function sendRawBreak() {
  // Send 32 null bytes to simulate a break condition
  let payload = '';
  for (let i = 0; i < 64; i++) payload += '\x00';
  fetch('/cmd', { method:'POST', headers:{'Content-Type':'text/plain'}, body:payload });
  const pre = output;
  pre.innerHTML += '<span class="error">&gt; [BREAK SIGNAL - 64 null bytes]</span>\n';
  if (autoScroll) pre.scrollTop = pre.scrollHeight;
}

function sendHardBreak() {
  fetch('/hardbreak');
  const pre = output;
  pre.innerHTML += '<span class="error">&gt; [HARDWARE BREAK - TX pulled LOW for 200ms]</span>\n';
  if (autoScroll) pre.scrollTop = pre.scrollHeight;
}

function sendPblProbe() {
  fetch('/pblprobe');
  const pre = output;
  pre.innerHTML += '<span class="error">&gt; [PBL DEBUG PROBE - trying baud 57600/38400/19200/9600]</span>\n';
  if (autoScroll) pre.scrollTop = pre.scrollHeight;
}

let bootInterruptActive = false;
function toggleBootInterrupt() {
  bootInterruptActive = !bootInterruptActive;
  fetch('/bootint?active=' + (bootInterruptActive ? '1' : '0'));
  const pre = output;
  pre.innerHTML += '<span class="' + (bootInterruptActive ? 'warning' : 'info') + '">&gt; Boot Interrupt ' + (bootInterruptActive ? 'ACTIVATED - will send Ctrl+C on reset' : 'DEACTIVATED') + '</span>\n';
  if (autoScroll) pre.scrollTop = pre.scrollHeight;
  document.getElementById('btn-boot-interrupt').textContent = bootInterruptActive ? 'STOP Boot Interrupt' : 'Boot Interrupt';
}

function runMacro(name) {
  fetch('/macro?name=' + name);
  const pre = output;
  pre.innerHTML += '<span class="info">&gt; [Running macro: ' + name + ']</span>\n';
  if (autoScroll) pre.scrollTop = pre.scrollHeight;
}

function clearOutput() {
  output.innerHTML = '';
  logBuffer = [];
  rxCount = 0;
  document.getElementById('rx-counter').textContent = 'RX: 0';
}

function downloadLog() {
  const blob = new Blob([logBuffer.join('\n')], {type:'text/plain'});
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = 'dstv_console_log_' + new Date().toISOString().slice(0,19).replace(/[:-]/g,'') + '.txt';
  a.click();
}

function toggleAutoScroll() {
  autoScroll = !autoScroll;
  document.getElementById('btn-autoscroll').textContent = 'AutoScroll ' + (autoScroll ? 'ON' : 'OFF');
}

input.addEventListener('keydown', function(e) {
  if (e.key === 'Enter') {
    sendCmd(input.value + '\n');
    input.value = '';
  }
});

document.getElementById('send-btn').onclick = function() {
  sendCmd(input.value + '\n');
  input.value = '';
};

function changeBaud(val) {
  fetch('/baud?rate=' + val);
  document.getElementById('baud-display').textContent = val;
  document.getElementById('baud-status').textContent = val + ' baud';
  document.getElementById('status').textContent = 'Changing baud to ' + val + '...';
}
</script>
</body>
</html>
)rawliteral";

// === UART Read Task (runs on core 0) ===
void uartReadTask(void*) {
  while (true) {
    while (Serial2.available()) {
      char c = Serial2.read();
      Serial.write(c);  // forward to USB serial for terminal access
      int next = (head + 1) % BUFFER_SIZE;
      if (next != tail) {
        ringBuffer[head] = c;
        head = next;
      }
    }
    // Also forward any Serial input to Serial2 (duplex bridge)
    while (Serial.available()) {
      char c = Serial.read();
      Serial2.write(c);
    }
    delay(1);
  }
}

// Hardware break signal - pulls TX line LOW for specified ms
void sendHardwareBreak(int durationMs = 150) {
  Serial2.end();
  pinMode(UART_TX_PIN, OUTPUT);
  digitalWrite(UART_TX_PIN, LOW);
  delay(durationMs);
  digitalWrite(UART_TX_PIN, HIGH);
  delay(10);
  pinMode(UART_TX_PIN, INPUT);
  Serial2.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
}

// === Boot Interrupt Task (runs on core 1) ===
void bootInterruptTask(void*) {
  TickType_t lastWake = xTaskGetTickCount();
  int seqPos = 0;
  const char seq[] = {0x03, ' ', '\r', '\n', 0x03, 0x03, '\r', 0x03, ' ', 0x03};
  const int seqLen = sizeof(seq);

  while (true) {
    if (bootInterruptMode) {
      // Send one character at a time with proper spacing
      Serial2.write(seq[seqPos]);
      seqPos = (seqPos + 1) % seqLen;

      if (millis() - bootInterruptStart > BOOT_INTERRUPT_DURATION) {
        bootInterruptMode = false;
      }
      // Yield for ~120ms between characters to avoid UART buffer overflow
      vTaskDelayUntil(&lastWake, 120 / portTICK_PERIOD_MS);
    } else {
      seqPos = 0;
      vTaskDelayUntil(&lastWake, 50 / portTICK_PERIOD_MS);
    }
  }
}

// === PBL debug probe: try different baud rates + break signal ===
// Some STM PBLs switch baud rate after break or accept input at different speeds
void pblDebugProbe() {
  int bauds[] = {115200, 57600, 38400, 19200, 9600, 115200};
  
  for (int i = 0; i < 5; i++) {
    // Send hardware break
    sendHardwareBreak(200);
    delay(100);
    
    // Switch to different baud and try debug characters
    Serial2.end();
    delay(50);
    Serial2.begin(bauds[i], SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
    delay(100);
    
    const char probes[] = {'?', 'h', 'H', 'P', 'p', '\x03', ' ', '\r', 'b', 'B', '0', '1', '2', 't', 'T'};
    for (int j = 0; j < sizeof(probes); j++) {
      Serial2.write(probes[j]);
      delay(30);
    }
    delay(200);
  }
  
  // Restore original baud
  Serial2.end();
  delay(50);
  Serial2.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
}

// === Serve main page ===
void handleRoot() {
  server.send(200, "text/html", INDEX_HTML);
}

// === SSE Stream ===
void handleStream() {
  sseClient = server.client();
  server.sendContent("HTTP/1.1 200 OK\r\n");
  server.sendContent("Content-Type: text/event-stream\r\n");
  server.sendContent("Cache-Control: no-cache\r\n");
  server.sendContent("Connection: keep-alive\r\n");
  server.sendContent("Access-Control-Allow-Origin: *\r\n");
  server.sendContent("\r\n");

  unsigned long lastSend = 0;
  char tempBuf[512];
  int tempIdx = 0;

  while (WiFi.status() == WL_CONNECTED && sseClient.connected()) {
    bool sent = false;
    while (tail != head) {
      char c = ringBuffer[tail];
      tail = (tail + 1) % BUFFER_SIZE;
      tempBuf[tempIdx++] = c;
      if (tempIdx >= 500 || (tail == head)) {
        tempBuf[tempIdx] = '\0';
        String line = String(tempBuf);
        line.replace("\n", "\\n");
        line.replace("\r", "\\r");
        server.sendContent("data: " + line + "\n\n");
        tempIdx = 0;
        sent = true;
      }
    }
    if (tempIdx > 0) {
      tempBuf[tempIdx] = '\0';
      String line = String(tempBuf);
      line.replace("\n", "\\n");
      line.replace("\r", "\\r");
      server.sendContent("data: " + line + "\n\n");
      tempIdx = 0;
      sent = true;
    }

    // Send status updates
    static unsigned long lastStatus = 0;
    if (millis() - lastStatus > 1000) {
      String status = "data: __STATUS__:" + String(bootInterruptMode ? "Active|bootint" : "Connected") + "\n\n";
      server.sendContent(status);
      lastStatus = millis();
    }

    if (!sent && (millis() - lastSend > 15000)) {
      server.sendContent(": keepalive\n\n");
      lastSend = millis();
    }
    delay(10);
  }
}

// === Send command to decoder ===
void handleCmd() {
  if (server.method() == HTTP_POST) {
    String cmd = server.arg("plain");
    for (int i = 0; i < cmd.length(); i++) {
      Serial2.write(cmd[i]);
    }
    server.send(200, "text/plain", "ok");
  } else {
    server.send(405, "text/plain", "POST only");
  }
}

// === Run a macro ===
void handleMacro() {
  if (server.hasArg("name")) {
    String name = server.arg("name");
    
    // Special macros that trigger actions instead of sending serial data
    if (name == "pbl_probe") {
      server.send(200, "text/plain", "PBL debug probe started");
      delay(100);
      pblDebugProbe();
      return;
    }
    if (name == "hard_break") {
      sendHardwareBreak(200);
      server.send(200, "text/plain", "Hardware break sent");
      return;
    }
    
    if (macros.find(name) != macros.end()) {
      Macro& m = macros[name];
      for (const String& cmd : m.commands) {
        for (int i = 0; i < cmd.length(); i++) {
          Serial2.write(cmd[i]);
        }
        delay(200); // Small delay between commands
      }
      server.send(200, "text/plain", "Running macro: " + name);
    } else {
      server.send(404, "text/plain", "Macro not found: " + name);
    }
  }
}

// === Send hardware break signal ===
void handleHardBreak() {
  sendHardwareBreak(200);
  server.send(200, "text/plain", "Hardware break sent (200ms)");
}

// === Run PBL debug probe ===
void handlePblProbe() {
  server.send(200, "text/plain", "PBL debug probe started");
  delay(100);
  pblDebugProbe();
}

// === Toggle boot interrupt mode ===
void handleBootInterrupt() {
  if (server.hasArg("active")) {
    if (server.arg("active") == "1") {
      bootInterruptMode = true;
      bootInterruptStart = millis();
      server.send(200, "text/plain", "Boot interrupt activated");
    } else {
      bootInterruptMode = false;
      server.send(200, "text/plain", "Boot interrupt deactivated");
    }
  }
}

// === Change baud rate ===
void handleBaud() {
  if (server.hasArg("rate")) {
    int rate = server.arg("rate").toInt();
    if (rate > 0) {
      // Disable boot interrupt while changing baud
      bool wasBootInt = bootInterruptMode;
      bootInterruptMode = false;
      
      Serial2.end();
      delay(100);
      Serial2.begin(rate, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
      
      // Restore boot interrupt if it was active
      bootInterruptMode = wasBootInt;
      if (wasBootInt) bootInterruptStart = millis();
      
      server.send(200, "text/plain", "baud changed to " + String(rate));
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n\n===== DStv 4S Exploitation Console =====");
  Serial.println("Starting up...");

  Serial2.begin(UART_BAUD, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);

  // Create tasks
  xTaskCreatePinnedToCore(uartReadTask, "uart_read", 4096, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(bootInterruptTask, "boot_int", 3072, NULL, 1, NULL, 1);

  // Initialize macros
  initMacros();

  // Connect WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  int attempts = 0;
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED && attempts < 40) {
    delay(500);
    attempts++;
    Serial.print(".");
  }
  Serial.println();
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("WiFi connected: " + WiFi.localIP().toString());
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.softAP("DStv-Console", "dstv1234");
    Serial.println("AP mode: " + WiFi.softAPIP().toString());
  }

  // Setup web server routes
  server.on("/", handleRoot);
  server.on("/stream", handleStream);
  server.on("/cmd", HTTP_POST, handleCmd);
  server.on("/macro", handleMacro);
  server.on("/bootint", handleBootInterrupt);
  server.on("/hardbreak", handleHardBreak);
  server.on("/pblprobe", handlePblProbe);
  server.on("/baud", handleBaud);
  server.begin();

  Serial.println("Web server started");
  Serial.println("Open http://" + (WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : WiFi.softAPIP().toString()) + "/");
}

void loop() {
  server.handleClient();
}
