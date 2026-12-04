// Casa Segura - ESP32-CAM (AI Thinker) + PIR HC-SR501 -> Supabase
// Fluxo: PIR dispara -> tira foto -> loga no Supabase Auth -> INSERT em "eventos"
// A foto vai como data URI (data:image/jpeg;base64,...) na coluna "imagem",
// que e o formato que o painel ja aceita (urlSegura permite "data:image/").

#include "esp_camera.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "mbedtls/base64.h"

// ===================== PREENCHA AQUI =====================
const char* WIFI_SSID  = ".";
const char* WIFI_SENHA = "12345678";

const char* SUPABASE_URL      = "https://ptpefjblvctvkgbopnoo.supabase.co";
const char* SUPABASE_ANON_KEY = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6InB0cGVmamJsdmN0dmtnYm9wbm9vIiwicm9sZSI6ImFub24iLCJpYXQiOjE3OTA4MTE0MjQsImV4cCI6MjEwNjM4NzQyNH0.YsRAx1IUUxsfeIlhymYWtt4-K53_8piIbDE5B_sipuA";

// Usuario do DISPOSITIVO (criado em Authentication > Users, com Auto Confirm)
// Evite aspas e barra invertida na senha.
const char* DISP_EMAIL = "math.10.alcantara@gmail.com";
const char* DISP_SENHA = "123456";

const char* LOCAL_EVENTO = "Entrada";
const char* CAMERA_ID    = "CAM-01";
// =========================================================

#define PIN_PIR             13
#define AQUECIMENTO_MS      60000UL   // PIR precisa de 30-60 s para estabilizar
#define INTERVALO_MIN_MS    30000UL   // intervalo minimo entre disparos
#define ENVIAR_TESTE_AO_LIGAR 0       // 1 = manda um evento de teste ao ligar (sem PIR)

// Pinos da AI Thinker ESP32-CAM
#define PWDN_GPIO_NUM  32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM   0
#define SIOD_GPIO_NUM  26
#define SIOC_GPIO_NUM  27
#define Y9_GPIO_NUM    35
#define Y8_GPIO_NUM    34
#define Y7_GPIO_NUM    39
#define Y6_GPIO_NUM    36
#define Y5_GPIO_NUM    21
#define Y4_GPIO_NUM    19
#define Y3_GPIO_NUM    18
#define Y2_GPIO_NUM     5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM  23
#define PCLK_GPIO_NUM  22

String tokenJwt;
unsigned long tokenExpiraEm = 0;
unsigned long ultimoDisparo = 0;

bool iniciarCamera() {
  camera_config_t c = {};
  c.ledc_channel = LEDC_CHANNEL_0;
  c.ledc_timer   = LEDC_TIMER_0;
  c.pin_d0 = Y2_GPIO_NUM;  c.pin_d1 = Y3_GPIO_NUM;
  c.pin_d2 = Y4_GPIO_NUM;  c.pin_d3 = Y5_GPIO_NUM;
  c.pin_d4 = Y6_GPIO_NUM;  c.pin_d5 = Y7_GPIO_NUM;
  c.pin_d6 = Y8_GPIO_NUM;  c.pin_d7 = Y9_GPIO_NUM;
  c.pin_xclk = XCLK_GPIO_NUM;
  c.pin_pclk = PCLK_GPIO_NUM;
  c.pin_vsync = VSYNC_GPIO_NUM;
  c.pin_href = HREF_GPIO_NUM;
  c.pin_sccb_sda = SIOD_GPIO_NUM;
  c.pin_sccb_scl = SIOC_GPIO_NUM;
  c.pin_pwdn = PWDN_GPIO_NUM;
  c.pin_reset = RESET_GPIO_NUM;
  c.xclk_freq_hz = 20000000;
  c.pixel_format = PIXFORMAT_JPEG;
  c.frame_size = FRAMESIZE_VGA;      // 640x480: leve para subir pelo Wi-Fi
  c.jpeg_quality = 14;               // 10 = melhor/maior, 63 = pior/menor
  c.fb_count = 2;
  c.fb_location = CAMERA_FB_IN_PSRAM;
  c.grab_mode = CAMERA_GRAB_LATEST;

  esp_err_t err = esp_camera_init(&c);
  if (err != ESP_OK) {
    Serial.printf("Camera FALHOU: 0x%x\n", err);
    return false;
  }
  Serial.println("Camera OK");
  return true;
}

void conectarWiFi() {
  Serial.printf("Conectando ao Wi-Fi \"%s\"", WIFI_SSID);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);   // evita o Wi-Fi "dormir" e recusar conexoes
  WiFi.begin(WIFI_SSID, WIFI_SENHA);
  unsigned long ini = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - ini < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Wi-Fi OK. IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Wi-Fi FALHOU (confira nome/senha e se a rede e 2.4 GHz). Reiniciando...");
    delay(2000);
    ESP.restart();
  }
}

bool fazerLogin() {
  WiFiClientSecure client;
  client.setInsecure();  // sem validar certificado: ok para trabalho academico
  client.setHandshakeTimeout(30);
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(client, String(SUPABASE_URL) + "/auth/v1/token?grant_type=password")) {
    Serial.println("Login: http.begin falhou");
    return false;
  }
  http.addHeader("apikey", SUPABASE_ANON_KEY);
  http.addHeader("Content-Type", "application/json");
  String corpo = String("{\"email\":\"") + DISP_EMAIL + "\",\"password\":\"" + DISP_SENHA + "\"}";
  int codigo = http.POST(corpo);
  String resp = http.getString();
  http.end();

  if (codigo != 200) {
    Serial.printf("Login FALHOU: HTTP %d (%s)\n%s\n", codigo, HTTPClient::errorToString(codigo).c_str(), resp.c_str());
    return false;
  }
  int i = resp.indexOf("\"access_token\":\"");
  if (i < 0) { Serial.println("Login: access_token nao encontrado"); return false; }
  i += 16;
  int f = resp.indexOf('"', i);
  tokenJwt = resp.substring(i, f);
  tokenExpiraEm = millis() + 50UL * 60UL * 1000UL;  // token vale ~1 h; renova antes
  Serial.println("Login Supabase OK");
  return true;
}

bool garantirLogin() {
  if (tokenJwt.length() > 0 && millis() <= tokenExpiraEm) return true;
  for (int t = 1; t <= 3; t++) {
    Serial.printf("Login tentativa %d (RSSI %d dBm, heap livre %u)\n", t, WiFi.RSSI(), (unsigned)ESP.getFreeHeap());
    if (fazerLogin()) return true;
    delay(2000);
  }
  return false;
}

bool enviarEvento(camera_fb_t* fb, const char* evento) {
  if (!garantirLogin()) return false;

  char cab[256];
  int nCab = snprintf(cab, sizeof(cab),
    "{\"evento\":\"%s\",\"local\":\"%s\",\"camera\":\"%s\",\"acao\":\"necessaria\","
    "\"imagem\":\"data:image/jpeg;base64,", evento, LOCAL_EVENTO, CAMERA_ID);

  size_t tamB64 = 0;
  mbedtls_base64_encode(NULL, 0, &tamB64, fb->buf, fb->len);  // so calcula o tamanho
  size_t total = nCab + tamB64 + 2;

  uint8_t* buf = (uint8_t*)ps_malloc(total + 1);
  if (!buf) buf = (uint8_t*)malloc(total + 1);
  if (!buf) { Serial.println("Sem memoria para o envio"); return false; }

  memcpy(buf, cab, nCab);
  size_t escrito = 0;
  mbedtls_base64_encode(buf + nCab, tamB64 + 1, &escrito, fb->buf, fb->len);
  size_t len = nCab + escrito;
  buf[len++] = '"';
  buf[len++] = '}';

  bool ok = false;
  for (int t = 1; t <= 3 && !ok; t++) {
    WiFiClientSecure client;
    client.setInsecure();
    client.setHandshakeTimeout(30);
    HTTPClient http;
    http.setTimeout(30000);
    if (http.begin(client, String(SUPABASE_URL) + "/rest/v1/eventos")) {
      http.addHeader("apikey", SUPABASE_ANON_KEY);
      http.addHeader("Authorization", "Bearer " + tokenJwt);
      http.addHeader("Content-Type", "application/json");
      http.addHeader("Prefer", "return=minimal");
      int codigo = http.POST(buf, len);
      if (codigo == 201) {
        Serial.printf("Evento enviado (%u bytes). HTTP 201\n", (unsigned)len);
        ok = true;
      } else {
        Serial.printf("INSERT tentativa %d FALHOU: HTTP %d (%s)\n%s\n", t, codigo,
                      HTTPClient::errorToString(codigo).c_str(), http.getString().c_str());
        if (codigo == 401) { tokenJwt = ""; http.end(); break; }  // novo login na proxima
      }
      http.end();
    } else {
      Serial.println("INSERT: http.begin falhou");
    }
    if (!ok) delay(2000);
  }
  free(buf);
  return ok;
}

camera_fb_t* capturar() {
  // descarta os primeiros quadros (costumam sair escuros/esverdeados)
  for (int i = 0; i < 2; i++) {
    camera_fb_t* d = esp_camera_fb_get();
    if (d) esp_camera_fb_return(d);
  }
  return esp_camera_fb_get();
}

void dispararEvento(const char* evento) {
  Serial.printf("Disparo: %s\n", evento);
  camera_fb_t* fb = capturar();
  if (!fb) { Serial.println("Falha ao capturar foto"); return; }
  Serial.printf("Foto: %u bytes\n", (unsigned)fb->len);
  enviarEvento(fb, evento);
  esp_camera_fb_return(fb);
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=== Casa Segura ===");

  pinMode(PIN_PIR, INPUT_PULLDOWN);

  if (!iniciarCamera()) {
    Serial.println("Reiniciando em 5 s...");
    delay(5000);
    ESP.restart();
  }
  conectarWiFi();

#if ENVIAR_TESTE_AO_LIGAR
  dispararEvento("Teste de conexao");
#endif

  Serial.println("Aquecendo o PIR (60 s)...");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi caiu, reconectando...");
    WiFi.reconnect();
    delay(3000);
    return;
  }

  static bool avisouPronto = false;
  if (millis() < AQUECIMENTO_MS) { delay(100); return; }
  if (!avisouPronto) { Serial.println("PIR pronto. Monitorando."); avisouPronto = true; }

  // So conta a SUBIDA do sinal (LOW -> HIGH), nao o tempo que fica em HIGH
  static int anterior = LOW;
  static unsigned long inicioHigh = 0;
  int atual = digitalRead(PIN_PIR);
  if (atual != anterior) {
    if (atual == HIGH) {
      inicioHigh = millis();
      Serial.println("PIR: HIGH");
      delay(200);                                  // filtro de ruido: precisa continuar HIGH
      if (digitalRead(PIN_PIR) == HIGH && millis() - ultimoDisparo >= INTERVALO_MIN_MS) {
        ultimoDisparo = millis();
        dispararEvento("Movimento detectado");
      }
    } else {
      Serial.printf("PIR: LOW (ficou HIGH por %lu s)\n", (millis() - inicioHigh) / 1000);
    }
    anterior = digitalRead(PIN_PIR);
  }
  delay(50);
}