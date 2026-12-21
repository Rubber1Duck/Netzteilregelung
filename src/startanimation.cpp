#include "startanimation.h"

namespace
{
constexpr uint32_t BUILD_MS = 3000;
constexpr uint32_t STAR_HOLD_MS = 3000;
constexpr uint32_t MORPH_MS = 1200;
constexpr uint32_t TITLE_HOLD_MS = 2000;
constexpr uint32_t SUBTITLE_HOLD_MS = 3000;
constexpr uint32_t FRAME_MS = 40;

struct Point
{
  uint8_t x;
  uint8_t y;
};

constexpr Point star[] = {
    {64, 0}, {71, 22}, {95, 22}, {76, 36}, {83, 63},
    {64, 47}, {45, 63}, {52, 36}, {33, 22}, {57, 22}, {64, 0}};
Point starPixels[2048];
Point textPixels[1120];
uint16_t starCount = 0;
uint16_t textCount = 0;
uint32_t startedAt = 0;
uint32_t lastFrame = 0;
bool active = false;

void drawStar(Adafruit_SH1106G &display)
{
  constexpr uint8_t segments = sizeof(star) / sizeof(star[0]) - 1;
  for (uint8_t i = 0; i < segments; ++i)
    display.fillTriangle(64, 32, star[i].x, star[i].y,
                         star[i + 1].x, star[i + 1].y, SH110X_WHITE);
}

void drawAssemblingStar(Adafruit_SH1106G &display, uint32_t elapsed)
{
  for (uint16_t i = 0; i < starCount; ++i)
  {
    uint32_t hash = i * 0x9E3779B9UL;
    hash ^= hash >> 16;
    hash *= 0x7FEB352DUL;
    hash ^= hash >> 15;
    int32_t x = hash % display.width();
    int32_t y = (hash >> 8) % display.height();
    uint32_t delayMs = (hash >> 16) % 800;
    int32_t progress = elapsed > delayMs
                           ? (elapsed - delayMs) * 1024 / (BUILD_MS - delayMs)
                           : 0;
    progress = (progress * progress / 1024) * (3072 - 2 * progress) / 1024;
    const Point &to = starPixels[i];
    display.drawPixel(x + (to.x - x) * progress / 1024,
                      y + (to.y - y) * progress / 1024, SH110X_WHITE);
  }
}

void drawText(Adafruit_SH1106G &display)
{
  display.setTextColor(SH110X_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 24);
  display.print(F("PSTAR Tec"));
}

template <size_t N>
bool capturePixels(Adafruit_SH1106G &display, Point (&pixels)[N], uint16_t &count)
{
  count = 0;
  for (int16_t y = 0; y < display.height(); ++y)
    for (int16_t x = 0; x < display.width(); ++x)
      if (display.getPixel(x, y))
      {
        if (count == N)
          return false;
        pixels[count++] = {static_cast<uint8_t>(x), static_cast<uint8_t>(y)};
      }
  return count > 0;
}
}

void beginStartAnimation(Adafruit_SH1106G &display)
{
  display.clearDisplay();
  drawStar(display);
  bool starCaptured = capturePixels(display, starPixels, starCount);
  display.clearDisplay();
  drawText(display);
  bool textCaptured = capturePixels(display, textPixels, textCount);
  display.clearDisplay();
  display.display();
  if (!starCaptured || !textCaptured)
  {
    Serial.println(F("Startanimation konnte nicht initialisiert werden"));
    active = false;
    return;
  }
  startedAt = millis();
  lastFrame = startedAt - FRAME_MS;
  active = true;
}

bool updateStartAnimation(Adafruit_SH1106G &display, const char *version)
{
  if (!active)
    return false;

  uint32_t now = millis();
  uint32_t elapsed = now - startedAt;
  if (elapsed >= BUILD_MS + STAR_HOLD_MS + MORPH_MS + TITLE_HOLD_MS + SUBTITLE_HOLD_MS)
  {
    active = false;
    return false;
  }
  if (now - lastFrame < FRAME_MS)
    return true;
  lastFrame = now;

  display.clearDisplay();
  if (elapsed < BUILD_MS)
    drawAssemblingStar(display, elapsed);
  else if (elapsed < BUILD_MS + STAR_HOLD_MS)
    drawStar(display);
  else if (elapsed < BUILD_MS + STAR_HOLD_MS + MORPH_MS && starCount > 0 && textCount > 0)
  {
    int32_t progress = elapsed - BUILD_MS - STAR_HOLD_MS;
    uint16_t particleCount = max(starCount, textCount);
    for (uint16_t i = 0; i < particleCount; ++i)
    {
      const Point &from = starPixels[static_cast<uint32_t>(i) * starCount / particleCount];
      const Point &to = textPixels[static_cast<uint32_t>(i) * textCount / particleCount];
      display.drawPixel(from.x + (to.x - from.x) * progress / static_cast<int32_t>(MORPH_MS),
                        from.y + (to.y - from.y) * progress / static_cast<int32_t>(MORPH_MS),
                        SH110X_WHITE);
    }
  }
  else
  {
    drawText(display);
    if (elapsed >= BUILD_MS + STAR_HOLD_MS + MORPH_MS + TITLE_HOLD_MS)
    {
      display.setTextSize(1);
      display.setCursor(19, 44);
      display.print(F("Charger Control"));
      int versionWidth = 6 * (8 + static_cast<int>(strlen(version)));
      display.setCursor((display.width() - versionWidth) / 2, 56);
      display.print(F("Version "));
      display.print(version);
    }
  }
  display.display();
  return true;
}

void cancelStartAnimation()
{
  active = false;
}