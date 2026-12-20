#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <TFT_eSPI.h>
#include <TJpg_Decoder.h>
#include <ESP32Encoder.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BME680.h>
#include <mbedtls/base64.h>
#include <esp_sleep.h>
#include <driver/uart.h>

#include <SFPro.h>

// Wi-Fi & Spotify Credentials
const char *WIFI_SSID = "";
const char *WIFI_PASS = "";
const char *CLIENT_ID = "";
const char *CLIENT_SECRET = "";
const char *REFRESH_TOKEN = "";

// Exact Hardware Pinout
#define ENC_SW_PIN 14
#define ENC_DT_PIN 27
#define ENC_CLK_PIN 13

#define BTN_LEFT 32
#define BTN_MID 33
#define BTN_RIGHT 25

#define TFT_BL_PIN 4
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22

// Display Brightness (0 - 255)
const uint8_t DISPLAY_BRIGHTNESS = 90; // ~35% brightness (adjust 30..255)

// Mode Definitions
enum AppMode
{
  MODE_SPOTIFY = 0,
  MODE_METEO = 1,
  MODE_MACROS = 2,
  MODE_COUNT = 3
};

AppMode currentMode = MODE_SPOTIFY;
bool modeNeedsRedraw = true;

// Display & Offscreen Buffers
TFT_eSPI tft = TFT_eSPI();
TFT_eSprite canvas = TFT_eSprite(&tft);
uint16_t coverArt[64 * 64];
bool hasCoverArt = false;

uint8_t palR[3] = {24, 18, 45};
uint8_t palG[3] = {55, 110, 35};
uint8_t palB[3] = {45, 65, 85};

// Sensors & Encoder
ESP32Encoder encoder;
Adafruit_BME680 bme;
bool bmeReady = false;

// Spotify & Lyrics State
String accessToken = "";
unsigned long tokenExpireTime = 0;
unsigned long lastSpotifyPoll = 0;
const unsigned long SPOTIFY_POLL_MS = 3500;

String currentTrack = "Nothing Playing";
String currentArtist = "";
String lastImageUrl = "";
bool isPlaying = false;
long trackProgressMs = 0;
long trackDurationMs = 1;
unsigned long lastProgressSyncMs = 0;

String lyricPrev = "";
String lyricSung = "";
String lyricUnsung = "";
String lyricNext = "";
bool hasSyncedLyrics = false;

// PC Sleep Sync State
unsigned long lastPcHeartbeatMs = 0;
const unsigned long PC_SLEEP_TIMEOUT_MS = 7500;
String serialRxBuf = "";

// Meteo State
unsigned long lastMeteoPoll = 0;
const unsigned long METEO_POLL_MS = 2500;
float tempC = 0.0f, humidityPct = 0.0f, pressureHpa = 0.0f, gasKOhm = 0.0f;

// Button & FN State Machine
bool midHeld = false;
bool midUsedAsModifier = false;
unsigned long lastBtnTime = 0;
const unsigned long DEBOUNCE_MS = 220;

// Backlight PWM Helpers
void initBacklightPWM(uint8_t level)
{
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(TFT_BL_PIN, 5000, 8);
  ledcWrite(TFT_BL_PIN, level);
#else
  ledcSetup(0, 5000, 8);
  ledcAttachPin(TFT_BL_PIN, 0);
  ledcWrite(0, level);
#endif
}

void turnOffBacklightHard()
{
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcDetach(TFT_BL_PIN);
#else
  ledcDetachPin(TFT_BL_PIN);
#endif
  pinMode(TFT_BL_PIN, OUTPUT);
  digitalWrite(TFT_BL_PIN, LOW);
}

// Convert UTF-8 Diacritics (Czech/European) to Clean ASCII
// Romanize Cyrillic UTF-8 to Latin while preserving Czech/Latin diacritics
String romanizeCyrillic(const String &in)
{
  String out = "";
  out.reserve(in.length() * 2);
  size_t i = 0;

  while (i < in.length())
  {
    uint8_t c = (uint8_t)in[i];
    if (c < 0x80)
    {
      out += (char)c;
      i++;
    }
    else if ((c == 0xD0 || c == 0xD1 || c == 0xD2) && (i + 1 < in.length()))
    {
      uint16_t code = (c << 8) | (uint8_t)in[i + 1];
      switch (code)
      {
      // Uppercase Cyrillic
      case 0xD090:
        out += "A";
        break;
      case 0xD091:
        out += "B";
        break;
      case 0xD092:
        out += "V";
        break;
      case 0xD093:
        out += "G";
        break;
      case 0xD094:
        out += "D";
        break;
      case 0xD095:
        out += "E";
        break;
      case 0xD081:
        out += "Yo";
        break;
      case 0xD096:
        out += "Zh";
        break;
      case 0xD097:
        out += "Z";
        break;
      case 0xD098:
        out += "I";
        break;
      case 0xD099:
        out += "J";
        break;
      case 0xD09A:
        out += "K";
        break;
      case 0xD09B:
        out += "L";
        break;
      case 0xD09C:
        out += "M";
        break;
      case 0xD09D:
        out += "N";
        break;
      case 0xD09E:
        out += "O";
        break;
      case 0xD09F:
        out += "P";
        break;
      case 0xD0A0:
        out += "R";
        break;
      case 0xD0A1:
        out += "S";
        break;
      case 0xD0A2:
        out += "T";
        break;
      case 0xD0A3:
        out += "U";
        break;
      case 0xD0A4:
        out += "F";
        break;
      case 0xD0A5:
        out += "Kh";
        break;
      case 0xD0A6:
        out += "Ts";
        break;
      case 0xD0A7:
        out += "Ch";
        break;
      case 0xD0A8:
        out += "Sh";
        break;
      case 0xD0A9:
        out += "Shch";
        break;
      case 0xD0AA:
        break; // Ъ
      case 0xD0AB:
        out += "Y";
        break;
      case 0xD0AC:
        break; // Ь
      case 0xD0AD:
        out += "E";
        break;
      case 0xD0AE:
        out += "Yu";
        break;
      case 0xD0AF:
        out += "Ya";
        break;
      case 0xD084:
        out += "Ye";
        break;
      case 0xD086:
        out += "I";
        break;
      case 0xD087:
        out += "Yi";
        break;
      case 0xD290:
        out += "G";
        break;

      // Lowercase Cyrillic
      case 0xD0B0:
        out += "a";
        break;
      case 0xD0B1:
        out += "b";
        break;
      case 0xD0B2:
        out += "v";
        break;
      case 0xD0B3:
        out += "g";
        break;
      case 0xD0B4:
        out += "d";
        break;
      case 0xD0B5:
        out += "e";
        break;
      case 0xD191:
        out += "yo";
        break;
      case 0xD0B6:
        out += "zh";
        break;
      case 0xD0B7:
        out += "z";
        break;
      case 0xD0B8:
        out += "i";
        break;
      case 0xD0B9:
        out += "j";
        break;
      case 0xD0BA:
        out += "k";
        break;
      case 0xD0BB:
        out += "l";
        break;
      case 0xD0BC:
        out += "m";
        break;
      case 0xD0BD:
        out += "n";
        break;
      case 0xD0BE:
        out += "o";
        break;
      case 0xD0BF:
        out += "p";
        break;
      case 0xD180:
        out += "r";
        break;
      case 0xD181:
        out += "s";
        break;
      case 0xD182:
        out += "t";
        break;
      case 0xD183:
        out += "u";
        break;
      case 0xD184:
        out += "f";
        break;
      case 0xD185:
        out += "kh";
        break;
      case 0xD186:
        out += "ts";
        break;
      case 0xD187:
        out += "ch";
        break;
      case 0xD188:
        out += "sh";
        break;
      case 0xD189:
        out += "shch";
        break;
      case 0xD18A:
        break; // ъ
      case 0xD18B:
        out += "y";
        break;
      case 0xD18C:
        break; // ь
      case 0xD18D:
        out += "e";
        break;
      case 0xD18E:
        out += "yu";
        break;
      case 0xD18F:
        out += "ya";
        break;
      case 0xD194:
        out += "ye";
        break;
      case 0xD196:
        out += "i";
        break;
      case 0xD197:
        out += "yi";
        break;
      case 0xD291:
        out += "g";
        break;
      default:
        break;
      }
      i += 2;
    }
    else
    {
      // Preserve Czech/Latin multi-byte UTF-8 sequences
      int len = 1;
      if ((c & 0xE0) == 0xC0)
        len = 2;
      else if ((c & 0xF0) == 0xE0)
        len = 3;
      else if ((c & 0xF8) == 0xF0)
        len = 4;

      for (int k = 0; k < len && (i + k) < in.length(); k++)
      {
        out += in[i + k];
      }
      i += len;
    }
  }
  return out;
}

// TJpg_Decoder Callback into RAM Buffer
bool coverJpgCallback(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t *bitmap)
{
  for (int16_t j = 0; j < h; j++)
  {
    int16_t dy = y + j;
    if (dy < 0 || dy >= 64)
      continue;
    for (int16_t i = 0; i < w; i++)
    {
      int16_t dx = x + i;
      if (dx < 0 || dx >= 64)
        continue;
      coverArt[dy * 64 + dx] = bitmap[j * w + i];
    }
  }
  return true;
}

// Extract 3 Darkened Dominant Colors from 64x64 Cover
void extractPaletteFromCover()
{
  const int sampleX[3] = {14, 48, 32};
  const int sampleY[3] = {14, 20, 50};

  for (int k = 0; k < 3; k++)
  {
    uint32_t sumR = 0, sumG = 0, sumB = 0;
    int count = 0;
    for (int dy = -4; dy <= 4; dy++)
    {
      for (int dx = -4; dx <= 4; dx++)
      {
        uint16_t c = coverArt[(sampleY[k] + dy) * 64 + (sampleX[k] + dx)];
        uint8_t r = ((c >> 11) & 0x1F) << 3;
        uint8_t g = ((c >> 5) & 0x3F) << 2;
        uint8_t b = (c & 0x1F) << 3;
        sumR += r;
        sumG += g;
        sumB += b;
        count++;
      }
    }
    palR[k] = (uint8_t)((sumR / count) * 0.42f);
    palG[k] = (uint8_t)((sumG / count) * 0.42f);
    palB[k] = (uint8_t)((sumB / count) * 0.42f);
  }
}

// Base64 Encode for Spotify Auth Header
String base64Encode(const String &input)
{
  size_t outLen = 0;
  unsigned char outBuf[256];
  mbedtls_base64_encode(outBuf, sizeof(outBuf), &outLen,
                        (const unsigned char *)input.c_str(), input.length());
  outBuf[outLen] = '\0';
  return String((char *)outBuf);
}

// Refresh Spotify OAuth Access Token
bool refreshSpotifyToken()
{
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, "https://accounts.spotify.com/api/token"))
    return false;

  String authHeader = "Basic " + base64Encode(String(CLIENT_ID) + ":" + String(CLIENT_SECRET));
  http.addHeader("Authorization", authHeader);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");

  String body = "grant_type=refresh_token&refresh_token=" + String(REFRESH_TOKEN);
  int httpCode = http.POST(body);

  if (httpCode == 200)
  {
    JsonDocument doc;
    deserializeJson(doc, http.getString());
    accessToken = doc["access_token"].as<String>();
    int expiresIn = doc["expires_in"] | 3600;
    tokenExpireTime = millis() + ((expiresIn - 60) * 1000UL);
    http.end();
    return true;
  }

  http.end();
  return false;
}

// Download 64x64 Album Art into RAM & Extract Gradient Colors
void fetchAlbumCover(const String &url)
{
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, url))
    return;
  int httpCode = http.GET();

  if (httpCode == 200)
  {
    int len = http.getSize();
    if (len > 0 && len < 20000)
    {
      uint8_t *jpgBuf = (uint8_t *)malloc(len);
      if (jpgBuf)
      {
        WiFiClient *stream = http.getStreamPtr();
        if (stream->readBytes(jpgBuf, len) == (size_t)len)
        {
          TJpgDec.drawJpg(0, 0, jpgBuf, len);
          hasCoverArt = true;
          extractPaletteFromCover();
        }
        free(jpgBuf);
      }
    }
  }
  http.end();
}

// Fetch Currently Playing Track & Progress
void pollSpotifyState()
{
  if (accessToken == "" || millis() > tokenExpireTime)
  {
    if (!refreshSpotifyToken())
      return;
  }

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  if (!http.begin(client, "https://api.spotify.com/v1/me/player/currently-playing"))
    return;
  http.addHeader("Authorization", "Bearer " + accessToken);

  int httpCode = http.GET();

  if (httpCode == 204)
  {
    currentTrack = "Nothing Playing";
    currentArtist = "";
    isPlaying = false;
    hasCoverArt = false;
    hasSyncedLyrics = false;
    lastImageUrl = "";
    http.end();
    return;
  }

  if (httpCode == 200)
  {
    JsonDocument filter;
    filter["is_playing"] = true;
    filter["progress_ms"] = true;
    filter["item"]["name"] = true;
    filter["item"]["duration_ms"] = true;
    filter["item"]["artists"][0]["name"] = true;
    filter["item"]["album"]["images"] = true;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));

    if (!err)
    {
      isPlaying = doc["is_playing"] | false;
      trackProgressMs = doc["progress_ms"] | 0L;
      trackDurationMs = doc["item"]["duration_ms"] | 1L;
      lastProgressSyncMs = millis();

      String newTrack = romanizeCyrillic(doc["item"]["name"] | "Unknown Track");
      String newArtist = romanizeCyrillic(doc["item"]["artists"][0]["name"] | "Unknown Artist");

      if (newTrack != currentTrack)
      {
        currentTrack = newTrack;
        currentArtist = newArtist;
        hasSyncedLyrics = false;
        lyricPrev = "";
        lyricSung = "";
        lyricUnsung = "";
        lyricNext = "";
        Serial.println("TRACK:" + currentArtist + " - " + currentTrack);
      }
      else
      {
        currentArtist = newArtist;
      }

      JsonArray images = doc["item"]["album"]["images"];
      String imgUrl = "";
      if (images.size() > 0)
      {
        imgUrl = images[images.size() - 1]["url"].as<String>();
      }

      if (imgUrl != "" && imgUrl != lastImageUrl)
      {
        lastImageUrl = imgUrl;
        fetchAlbumCover(imgUrl);
      }
    }
  }
  else if (httpCode == 401)
  {
    accessToken = "";
  }

  http.end();
}

// Helper: returns byte length of the UTF-8 character starting at str[idx]
int utf8CharLen(const String &str, int idx)
{
  uint8_t c = (uint8_t)str[idx];
  if (c < 0x80)
    return 1;
  if ((c & 0xE0) == 0xC0)
    return 2;
  if ((c & 0xF0) == 0xE0)
    return 3;
  if ((c & 0xF8) == 0xF0)
    return 4;
  return 1;
}

// Pixel-Width Marquee Scroll for Left-Column Track/Artist
String getScrolledTextPixel(const String &text, int maxPx, uint32_t tMs)
{
  if (canvas.textWidth(text) <= maxPx)
    return text;

  String padded = text + "   ";
  // Build array of byte start-indices for each UTF-8 character
  int charStarts[128];
  int charCount = 0;
  int idx = 0;
  while (idx < (int)padded.length() && charCount < 127)
  {
    charStarts[charCount++] = idx;
    idx += utf8CharLen(padded, idx);
  }
  charStarts[charCount] = padded.length();

  int startChar = (tMs / 320) % charCount;
  String out = "";
  for (int i = 0; i < charCount; i++)
  {
    int cIdx = (startChar + i) % charCount;
    String nextChar = padded.substring(charStarts[cIdx], charStarts[cIdx + 1]);
    if (canvas.textWidth(out + nextChar) > maxPx)
      break;
    out += nextChar;
  }
  return out;
}

void drawWrappedTwoToneLyric(const String &sung, const String &unsung, int x0, int y0, int maxW, int maxLines)
{
  String full = sung;
  if (sung.length() > 0 && unsung.length() > 0)
    full += " ";
  full += unsung;

  int sungLimit = sung.length();
  int line = 0;
  int idx = 0;
  int n = full.length();

  while (idx < n && line < maxLines)
  {
    while (idx < n && full[idx] == ' ')
      idx++;
    if (idx >= n)
      break;

    int endIdx = idx;
    int lastSpace = -1;
    int width = 0;

    while (endIdx < n)
    {
      int step = utf8CharLen(full, endIdx);
      if (endIdx + step > n)
        step = 1;
      String ch = full.substring(endIdx, endIdx + step);
      int cw = canvas.textWidth(ch);
      if (width + cw > maxW)
        break;
      if (ch == " ")
        lastSpace = endIdx;
      width += cw;
      endIdx += step;
    }

    if (endIdx < n && lastSpace > idx)
    {
      endIdx = lastSpace;
    }

    bool truncated = (line == maxLines - 1 && endIdx < n);
    if (truncated)
    {
      while (endIdx > idx && canvas.textWidth(full.substring(idx, endIdx) + "..") > maxW)
      {
        endIdx--;
        while (endIdx > idx && (((uint8_t)full[endIdx] & 0xC0) == 0x80))
          endIdx--;
      }
    }

    int curX = x0;
    int curY = y0 + (line * 17);
    int i = idx;
    while (i < endIdx)
    {
      int step = utf8CharLen(full, i);
      if (i + step > endIdx)
        step = 1;
      String ch = full.substring(i, i + step);
      canvas.setTextColor(i < sungLimit ? TFT_WHITE : 0x9CD3);
      canvas.drawString(ch, curX, curY);
      curX += canvas.textWidth(ch);
      i += step;
    }
    if (truncated)
    {
      canvas.setTextColor(0x9CD3);
      canvas.drawString("..", curX, curY);
    }

    idx = endIdx;
    line++;
  }
}

void drawWrappedDimLine(const String &text, int x0, int y0, int maxW, int maxLines, uint16_t color)
{
  canvas.setTextColor(color);
  int line = 0;
  int idx = 0;
  int n = text.length();

  while (idx < n && line < maxLines)
  {
    while (idx < n && text[idx] == ' ')
      idx++;
    if (idx >= n)
      break;

    int endIdx = idx;
    int lastSpace = -1;
    int width = 0;

    while (endIdx < n)
    {
      int step = utf8CharLen(text, endIdx);
      if (endIdx + step > n)
        step = 1;
      String ch = text.substring(endIdx, endIdx + step);
      int cw = canvas.textWidth(ch);
      if (width + cw > maxW)
        break;
      if (ch == " ")
        lastSpace = endIdx;
      width += cw;
      endIdx += step;
    }

    if (endIdx < n && lastSpace > idx)
    {
      endIdx = lastSpace;
    }

    String slice = text.substring(idx, endIdx);
    if (line == maxLines - 1 && endIdx < n)
    {
      while (slice.length() > 1 && canvas.textWidth(slice + "..") > maxW)
      {
        slice.remove(slice.length() - 1);
      }
      slice += "..";
    }

    canvas.drawString(slice, x0, y0 + (line * 14));
    idx = endIdx;
    line++;
  }
}

// Rounded-Corners of 64x64 Cover onto Sprite
void drawRoundedCover(int x0, int y0, int radius)
{
  int r2 = radius * radius;
  for (int y = 0; y < 64; y++)
  {
    for (int x = 0; x < 64; x++)
    {
      int dx = 0, dy = 0;
      if (x < radius && y < radius)
      {
        dx = radius - x;
        dy = radius - y;
      }
      else if (x >= 64 - radius && y < radius)
      {
        dx = x - (64 - radius - 1);
        dy = radius - y;
      }
      else if (x < radius && y >= 64 - radius)
      {
        dx = radius - x;
        dy = y - (64 - radius - 1);
      }
      else if (x >= 64 - radius && y >= 64 - radius)
      {
        dx = x - (64 - radius - 1);
        dy = y - (64 - radius - 1);
      }

      if (dx * dx + dy * dy <= r2)
      {
        canvas.drawPixel(x0 + x, y0 + y, coverArt[y * 64 + x]);
      }
    }
  }
}

// Render Animated Gradient and Lyrics Screen
void renderSpotifyFrame()
{
  uint32_t now = millis();
  float t = now * 0.00075f;

  float ax[3] = {
      45.0f + 35.0f * sinf(t),
      125.0f + 30.0f * cosf(t * 0.8f),
      85.0f + 45.0f * sinf(t * 0.6f + 2.1f)};
  float ay[3] = {
      35.0f + 25.0f * cosf(t * 0.9f),
      45.0f + 35.0f * sinf(t * 0.7f + 1.0f),
      105.0f + 20.0f * cosf(t * 1.1f)};

  for (int y = 0; y < 128; y += 4)
  {
    for (int x = 0; x < 160; x += 4)
    {
      float w0 = 1.0f / (((x - ax[0]) * (x - ax[0]) + (y - ay[0]) * (y - ay[0])) * 0.00045f + 0.35f);
      float w1 = 1.0f / (((x - ax[1]) * (x - ax[1]) + (y - ay[1]) * (y - ay[1])) * 0.00045f + 0.35f);
      float w2 = 1.0f / (((x - ax[2]) * (x - ax[2]) + (y - ay[2]) * (y - ay[2])) * 0.00045f + 0.35f);
      float wSum = w0 + w1 + w2;

      uint8_t r = (uint8_t)((palR[0] * w0 + palR[1] * w1 + palR[2] * w2) / wSum);
      uint8_t g = (uint8_t)((palG[0] * w0 + palG[1] * w1 + palG[2] * w2) / wSum);
      uint8_t b = (uint8_t)((palB[0] * w0 + palB[1] * w1 + palB[2] * w2) / wSum);

      canvas.fillRect(x, y, 4, 4, canvas.color565(r, g, b));
    }
  }

  for (int i = 0; i < MODE_COUNT; i++)
  {
    int cx = 140 + (i * 7);
    if (i == (int)currentMode)
    {
      canvas.fillCircle(cx, 6, 2, TFT_WHITE);
    }
    else
    {
      canvas.drawPixel(cx, 6, TFT_LIGHTGREY);
    }
  }

  if (currentTrack == "Nothing Playing")
  {
    canvas.setTextDatum(MC_DATUM);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString("Nothing Playing", 80, 64);
    canvas.pushSprite(0, 0);
    return;
  }

  if (hasCoverArt)
  {
    drawRoundedCover(6, 10, 6);
  }
  else
  {
    canvas.fillRoundRect(6, 10, 64, 64, 6, 0x2945);
  }

  canvas.setTextDatum(TC_DATUM);
  canvas.setTextColor(TFT_WHITE);
  canvas.drawString(getScrolledTextPixel(currentTrack, 66, now), 38, 79);

  canvas.setTextColor(0xCE79);
  canvas.drawString(getScrolledTextPixel(currentArtist, 66, now), 38, 97);

  long estProgress = trackProgressMs + (isPlaying ? (long)(now - lastProgressSyncMs) : 0L);
  if (estProgress > trackDurationMs)
    estProgress = trackDurationMs;
  int barW = (int)((64L * estProgress) / (trackDurationMs > 0 ? trackDurationMs : 1));
  canvas.fillRoundRect(6, 117, 64, 3, 1, 0x4208);
  if (barW > 0)
  {
    canvas.fillRoundRect(6, 117, barW, 3, 1, TFT_WHITE);
  }

  canvas.setTextDatum(TL_DATUM);
  if (hasSyncedLyrics && (lyricSung.length() > 0 || lyricUnsung.length() > 0 || lyricNext.length() > 0))
  {
    drawWrappedDimLine(lyricPrev, 76, 14, 78, 1, 0x9CD3);
    drawWrappedTwoToneLyric(lyricSung, lyricUnsung, 76, 30, 80, 3);
    drawWrappedDimLine(lyricNext, 76, 88, 80, 2, 0xAD55);
  }
  else
  {
    canvas.setTextColor(0xCE79);
    canvas.drawString(getScrolledTextPixel("NOW PLAYING", 78, now), 76, 30);
    canvas.setTextColor(TFT_WHITE);
    canvas.drawString(getScrolledTextPixel(currentTrack, 80, now), 76, 50);
    canvas.setTextColor(0xAD55);
    canvas.drawString(getScrolledTextPixel(currentArtist, 80, now), 76, 72);
  }

  canvas.pushSprite(0, 0);
}

// Top Mode Indicator Bar for Meteo & Macros
void drawModeHeader(const char *title, uint16_t accentColor)
{
  tft.fillRect(0, 0, 160, 22, 0x18E3);
  tft.setTextDatum(ML_DATUM);
  tft.setTextColor(accentColor, 0x18E3);
  tft.drawString(title, 8, 11, 2);

  for (int i = 0; i < MODE_COUNT; i++)
  {
    int cx = 132 + (i * 10);
    if (i == (int)currentMode)
    {
      tft.fillCircle(cx, 11, 3, accentColor);
    }
    else
    {
      tft.drawCircle(cx, 11, 3, TFT_LIGHTGREY);
    }
  }
}

// Read & Render BME680 Meteo Mode
void updateMeteoMode(bool forceRedraw)
{
  if (forceRedraw)
  {
    tft.fillScreen(TFT_BLACK);
    drawModeHeader("METEO", TFT_CYAN);
  }

  if (!bmeReady)
  {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_RED, TFT_BLACK);
    tft.drawString("BME680 Not Found!", 80, 74, 2);
    return;
  }

  if (!bme.performReading())
    return;

  tempC = bme.temperature;
  humidityPct = bme.humidity;
  pressureHpa = bme.pressure / 100.0f;
  gasKOhm = bme.gas_resistance / 1000.0f;

  tft.fillRect(0, 24, 160, 104, TFT_BLACK);
  tft.setTextDatum(TL_DATUM);

  char buf[32];

  tft.setTextColor(TFT_ORANGE, TFT_BLACK);
  snprintf(buf, sizeof(buf), "Temp:  %.1f C", tempC);
  tft.drawString(buf, 10, 30, 2);

  tft.setTextColor(TFT_CYAN, TFT_BLACK);
  snprintf(buf, sizeof(buf), "Hum:   %.1f %%", humidityPct);
  tft.drawString(buf, 10, 52, 2);

  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  snprintf(buf, sizeof(buf), "Press: %.0f hPa", pressureHpa);
  tft.drawString(buf, 10, 74, 2);

  uint16_t airColor = (gasKOhm > 50.0f) ? TFT_GREEN : (gasKOhm > 20.0f ? TFT_YELLOW : TFT_RED);
  tft.setTextColor(airColor, TFT_BLACK);
  snprintf(buf, sizeof(buf), "Air:   %.1f kOhm", gasKOhm);
  tft.drawString(buf, 10, 96, 2);
}

// Render Macropad Mode
void renderMacrosMode()
{
  tft.fillScreen(TFT_BLACK);
  drawModeHeader("MACROS", TFT_MAGENTA);

  const char *labels[3] = {"[1] COPY", "[2] PASTE", "[3] MUTE"};
  for (int i = 0; i < 3; i++)
  {
    int y = 30 + (i * 31);
    tft.drawRoundRect(10, y, 140, 25, 4, TFT_MAGENTA);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(labels[i], 80, y + 13, 2);
  }
}

// Enter ESP32 Light Sleep When PC Sleeps
void enterDeviceSleep()
{
  tft.fillScreen(TFT_BLACK);
  turnOffBacklightHard(); // Detach PWM and force GPIO 4 LOW so backlight stays off in sleep
  tft.writecommand(0x10); // ST7735 Sleep In (SLPIN)
  delay(20);

  uart_set_wakeup_threshold(UART_NUM_0, 3);
  esp_sleep_enable_uart_wakeup(UART_NUM_0);
  esp_light_sleep_start();

  // Execution resumes upon PC wake-up
  tft.writecommand(0x11); // ST7735 Sleep Out (SLPOUT)
  delay(120);
  initBacklightPWM(DISPLAY_BRIGHTNESS); // Restore dimmed PWM brightness
  lastPcHeartbeatMs = millis();
  modeNeedsRedraw = true;
}

// Parse Incoming Commands, Synced Lyrics from Python
void handleIncomingSerial()
{
  while (Serial.available() > 0)
  {
    char c = (char)Serial.read();
    if (c == '\n')
    {
      serialRxBuf.trim();
      if (serialRxBuf.length() > 0)
      {
        lastPcHeartbeatMs = millis();

        if (serialRxBuf == "CMD:SLEEP")
        {
          serialRxBuf = "";
          enterDeviceSleep();
          return;
        }
        else if (serialRxBuf.startsWith("LYRIC:"))
        {
          String payload = serialRxBuf.substring(6);
          int p1 = payload.indexOf('|');
          int p2 = payload.indexOf('|', p1 + 1);
          int p3 = payload.indexOf('|', p2 + 1);
          if (p1 >= 0 && p2 > p1 && p3 > p2)
          {
            lyricPrev = payload.substring(0, p1);
            lyricSung = payload.substring(p1 + 1, p2);
            lyricUnsung = payload.substring(p2 + 1, p3);
            lyricNext = payload.substring(p3 + 1);
            hasSyncedLyrics = true;
          }
        }
      }
      serialRxBuf = "";
    }
    else if (c != '\r')
    {
      if (serialRxBuf.length() < 180)
      {
        serialRxBuf += c;
      }
    }
  }
}

// Trigger Normal Single-Key Actions
void triggerModeButton(int keyIndex)
{
  if (currentMode == MODE_SPOTIFY)
  {
    if (keyIndex == 0)
      Serial.println("CMD:PREV");
    if (keyIndex == 1)
      Serial.println("CMD:PLAY_PAUSE");
    if (keyIndex == 2)
      Serial.println("CMD:NEXT");
    lastSpotifyPoll = millis() - SPOTIFY_POLL_MS + 600;
  }
  else if (currentMode == MODE_METEO)
  {
    lastMeteoPoll = 0;
  }
  else if (currentMode == MODE_MACROS)
  {
    if (keyIndex == 0)
      Serial.println("CMD:MACRO_1");
    if (keyIndex == 1)
      Serial.println("CMD:MACRO_2");
    if (keyIndex == 2)
      Serial.println("CMD:MACRO_3");
  }
}

// PCNT Encoder + 3-Key Carousel Controls
void handleControls()
{
  int64_t count = encoder.getCount();
  if (count >= 4)
  {
    Serial.println("CMD:VOL_UP");
    encoder.clearCount();
  }
  else if (count <= -4)
  {
    Serial.println("CMD:VOL_DOWN");
    encoder.clearCount();
  }

  unsigned long now = millis();

  if (digitalRead(ENC_SW_PIN) == LOW && (now - lastBtnTime > DEBOUNCE_MS))
  {
    Serial.println("CMD:PLAY_PAUSE");
    lastBtnTime = now;
    lastSpotifyPoll = now - SPOTIFY_POLL_MS + 600;
  }

  bool midDown = (digitalRead(BTN_MID) == LOW);

  if (midDown && !midHeld)
  {
    midHeld = true;
    midUsedAsModifier = false;
  }
  else if (!midDown && midHeld)
  {
    if (!midUsedAsModifier && (now - lastBtnTime > DEBOUNCE_MS))
    {
      triggerModeButton(1);
      lastBtnTime = now;
    }
    midHeld = false;
    midUsedAsModifier = false;
  }

  if (now - lastBtnTime > DEBOUNCE_MS)
  {
    if (digitalRead(BTN_LEFT) == LOW)
    {
      if (midHeld)
      {
        midUsedAsModifier = true;
        currentMode = (AppMode)((currentMode + MODE_COUNT - 1) % MODE_COUNT);
        modeNeedsRedraw = true;
      }
      else
      {
        triggerModeButton(0);
      }
      lastBtnTime = now;
    }
    else if (digitalRead(BTN_RIGHT) == LOW)
    {
      if (midHeld)
      {
        midUsedAsModifier = true;
        currentMode = (AppMode)((currentMode + 1) % MODE_COUNT);
        modeNeedsRedraw = true;
      }
      else
      {
        triggerModeButton(2);
      }
      lastBtnTime = now;
    }
  }
}

void setup()
{
  Serial.begin(115200);

  pinMode(ENC_SW_PIN, INPUT_PULLUP);
  pinMode(BTN_LEFT, INPUT_PULLUP);
  pinMode(BTN_MID, INPUT_PULLUP);
  pinMode(BTN_RIGHT, INPUT_PULLUP);

  ESP32Encoder::useInternalWeakPullResistors = puType::up;
  encoder.attachFullQuad(ENC_DT_PIN, ENC_CLK_PIN);
  encoder.clearCount();

  Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  if (bme.begin(0x76) || bme.begin(0x77))
  {
    bmeReady = true;
    bme.setTemperatureOversampling(BME680_OS_8X);
    bme.setHumidityOversampling(BME680_OS_2X);
    bme.setPressureOversampling(BME680_OS_4X);
    bme.setIIRFilterSize(BME680_FILTER_SIZE_3);
    bme.setGasHeater(320, 150);
  }

  // Initialize TFT first, THEN attach PWM to GPIO 4 so TFT_eSPI doesn't overwrite it
  tft.init();
  tft.setRotation(1);
  tft.setSwapBytes(true);
  tft.fillScreen(TFT_BLACK);
  initBacklightPWM(DISPLAY_BRIGHTNESS);

  canvas.setColorDepth(16);
  canvas.createSprite(160, 128);
  canvas.loadFont(MyFont);
  canvas.setTextWrap(false, false);

  TJpgDec.setJpgScale(1);
  TJpgDec.setCallback(coverJpgCallback);

  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.drawString("Connecting WiFi...", 80, 64, 2);

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED)
  {
    delay(300);
  }

  lastPcHeartbeatMs = millis();
  modeNeedsRedraw = true;
}

void loop()
{
  handleControls();
  handleIncomingSerial();

  unsigned long now = millis();

  if (now - lastPcHeartbeatMs > PC_SLEEP_TIMEOUT_MS)
  {
    enterDeviceSleep();
    return;
  }

  if (currentMode == MODE_SPOTIFY)
  {
    if (modeNeedsRedraw || (now - lastSpotifyPoll >= SPOTIFY_POLL_MS))
    {
      modeNeedsRedraw = false;
      lastSpotifyPoll = now;
      pollSpotifyState();
    }
    renderSpotifyFrame();
  }
  else if (currentMode == MODE_METEO)
  {
    if (modeNeedsRedraw || (now - lastMeteoPoll >= METEO_POLL_MS))
    {
      bool redraw = modeNeedsRedraw;
      modeNeedsRedraw = false;
      lastMeteoPoll = now;
      updateMeteoMode(redraw);
    }
  }
  else if (currentMode == MODE_MACROS)
  {
    if (modeNeedsRedraw)
    {
      modeNeedsRedraw = false;
      renderMacrosMode();
    }
  }
}