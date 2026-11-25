// Display and touch setup adapted from Waveshare's 05_LVGL_Widgets example.
#include <lvgl.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvCSTXXX.hpp>
#include <Wire.h>
#include "pin_config.h"

Arduino_ESP32QSPI bus(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 display(&bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 0, 0, 0, 0);
TouchDrvCST92xx touch;
volatile bool touchPending = false;

constexpr uint32_t hungerIntervalMs = 15000;
constexpr int hungerPerInterval = 5;
constexpr int hungerPerMeal = 25;
constexpr size_t bufferPixels = LCD_WIDTH * 24;

lv_obj_t *pet;
lv_obj_t *face;
lv_obj_t *hungerBar;
lv_obj_t *hungerLabel;
int hunger = 25;
uint32_t lastFrame;
uint32_t lastHungerIncrease;
uint32_t fedAt;
bool fedRecently = false;

void refreshPet() {
  lv_bar_set_value(hungerBar, hunger, LV_ANIM_ON);
  lv_label_set_text_fmt(hungerLabel, "Hunger %d%%", hunger);
  lv_label_set_text(face, fedRecently ? "^  U  ^" : hunger >= 60 ? "o  ~  o" : "o  u  o");
  lv_obj_set_style_bg_color(pet, lv_color_hex(hunger >= 60 ? 0xFFD487 : 0xA9F0C8), 0);
}

void feedPet(lv_event_t *) {
  hunger = max(0, hunger - hungerPerMeal);
  fedAt = millis();
  fedRecently = true;
  refreshPet();
}

void alignDisplayArea(lv_disp_drv_t *, lv_area_t *area) {
  // The AMOLED driver writes rectangles aligned to pairs of pixels.
  area->x1 &= ~1;
  area->y1 &= ~1;
  area->x2 |= 1;
  area->y2 |= 1;
}

void flushDisplay(lv_disp_drv_t *driver, const lv_area_t *area, lv_color_t *pixels) {
  const auto width = lv_area_get_width(area);
  const auto height = lv_area_get_height(area);
#if LV_COLOR_16_SWAP
  display.draw16bitBeRGBBitmap(area->x1, area->y1, &pixels->full, width, height);
#else
  display.draw16bitRGBBitmap(area->x1, area->y1, &pixels->full, width, height);
#endif
  lv_disp_flush_ready(driver);
}

void IRAM_ATTR onTouchInterrupt() {
  touchPending = true;
}

void readTouch(lv_indev_drv_t *, lv_indev_data_t *data) {
  static lv_indev_state_t state = LV_INDEV_STATE_REL;
  data->state = state;
  noInterrupts();
  const bool pending = touchPending;
  touchPending = false;
  interrupts();
  if (!pending) {
    return;
  }

  // This driver can return all five points even when asked for one.
  int16_t x[5], y[5];
  if (touch.getPoint(x, y, touch.getSupportTouchPoint())) {
    data->point.x = x[0];
    data->point.y = y[0];
    state = LV_INDEV_STATE_PR;
  } else {
    state = LV_INDEV_STATE_REL;
  }
  data->state = state;
}

void createInterface() {
  lv_obj_t *screen = lv_scr_act();
  lv_obj_set_style_bg_color(screen, lv_color_hex(0x142331), 0);
  lv_obj_set_style_text_color(screen, lv_color_hex(0xF4F5EA), 0);
  lv_obj_set_style_text_font(screen, &lv_font_montserrat_24, 0);

  lv_obj_t *name = lv_label_create(screen);
  lv_label_set_text(name, "Mochi");
  lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 42);

  pet = lv_obj_create(screen);
  lv_obj_clear_flag(pet, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(pet, 178, 138);
  lv_obj_set_style_radius(pet, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_border_width(pet, 0, 0);
  lv_obj_align(pet, LV_ALIGN_TOP_MID, 0, 100);

  face = lv_label_create(pet);
  lv_obj_set_style_text_font(face, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(face, lv_color_hex(0x142331), 0);
  lv_obj_center(face);

  hungerLabel = lv_label_create(screen);
  lv_obj_align(hungerLabel, LV_ALIGN_TOP_MID, 0, 276);

  hungerBar = lv_bar_create(screen);
  lv_obj_set_size(hungerBar, 250, 16);
  lv_obj_align(hungerBar, LV_ALIGN_TOP_MID, 0, 316);
  lv_bar_set_range(hungerBar, 0, 100);
  lv_obj_set_style_bg_color(hungerBar, lv_color_hex(0x324659), LV_PART_MAIN);
  lv_obj_set_style_bg_color(hungerBar, lv_color_hex(0xFFD487), LV_PART_INDICATOR);

  lv_obj_t *button = lv_btn_create(screen);
  lv_obj_set_size(button, 178, 60);
  lv_obj_align(button, LV_ALIGN_BOTTOM_MID, 0, -56);
  lv_obj_add_event_cb(button, feedPet, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *buttonLabel = lv_label_create(button);
  lv_label_set_text(buttonLabel, "Feed");
  lv_obj_center(buttonLabel);

  refreshPet();
}

void setup() {
  Serial.begin(115200);
  touch.setPins(TP_RST, TP_INT);
  const bool touchReady = touch.begin(Wire, CST92XX_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  touch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
  touch.setSwapXY(true);
  touch.setMirrorXY(true, false);

  if (!display.begin()) {
    Serial.println("AMOLED initialization failed");
    return;
  }
  display.setBrightness(200);
  bus.writeC8D8(0x36, 0xA0);

  static DMA_ATTR lv_color_t buffer[bufferPixels];
  static lv_disp_draw_buf_t drawBuffer;
  static lv_disp_drv_t displayDriver;
  lv_init();
  lv_disp_draw_buf_init(&drawBuffer, buffer, nullptr, bufferPixels);
  lv_disp_drv_init(&displayDriver);
  displayDriver.hor_res = LCD_WIDTH;
  displayDriver.ver_res = LCD_HEIGHT;
  displayDriver.draw_buf = &drawBuffer;
  displayDriver.rounder_cb = alignDisplayArea;
  displayDriver.flush_cb = flushDisplay;
  lv_disp_drv_register(&displayDriver);

  if (touchReady) {
    pinMode(TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(TP_INT), onTouchInterrupt, FALLING);
    static lv_indev_drv_t inputDriver;
    lv_indev_drv_init(&inputDriver);
    inputDriver.type = LV_INDEV_TYPE_POINTER;
    inputDriver.read_cb = readTouch;
    lv_indev_drv_register(&inputDriver);
  } else {
    Serial.println("Touch initialization failed");
  }

  createInterface();
  lastFrame = lastHungerIncrease = millis();
}

void loop() {
  if (!pet) {
    delay(100);
    return;
  }

  const uint32_t now = millis();
  lv_tick_inc(now - lastFrame);
  lastFrame = now;
  if (now - lastHungerIncrease >= hungerIntervalMs) {
    const uint32_t intervals = (now - lastHungerIncrease) / hungerIntervalMs;
    lastHungerIncrease += intervals * hungerIntervalMs;
    hunger = min(100, hunger + static_cast<int>(intervals) * hungerPerInterval);
    refreshPet();
  }
  if (fedRecently && now - fedAt >= 1500) {
    fedRecently = false;
    refreshPet();
  }
  lv_timer_handler();
  delay(5);
}
