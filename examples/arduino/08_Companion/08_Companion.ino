// Display and touch setup adapted from Waveshare's 05_LVGL_Widgets example.
#include <lvgl.h>
#include <Arduino_GFX_Library.h>
#include <TouchDrvCSTXXX.hpp>
#include <Wire.h>
#include <Preferences.h>
#include <SensorPCF85063.hpp>
#include <SensorQMI8658.hpp>
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include <time.h>
#include "pin_config.h"
#include "XPowersLib.h"
#include "MochiSprites.h"
#include "ClerCare.h"

Arduino_ESP32QSPI bus(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_CO5300 display(&bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 0, 0, 0, 0);
TouchDrvCST92xx touch;
volatile bool touchPending = false;

constexpr size_t bufferPixels = LCD_WIDTH * 24;
constexpr uint32_t rubDuration = 5000;
constexpr uint32_t laserDuration = 30000;

Preferences storage;
SensorPCF85063 rtc;
SensorQMI8658 imu;
XPowersPMU power;
cler::Care care;
bool storageReady, rtcReady, powerReady, imuReady;
uint32_t nowSeconds, lastClockRead, lastFrame, happyAt, messageAt;
bool happy;
const char *message = nullptr;
char wakeMessage[64];

lv_obj_t *home, *activity, *pet, *clockLabel, *stats, *hungerBar, *status, *feedButton;
lv_obj_t *clockHours, *clockMinutes;
lv_obj_t *gameLabel, *laserDot, *chasingCat;

enum class Game { None, Rubs, Laser };
Game game = Game::None;
uint32_t gameStarted, lastMotion;
int rubs;
float laserX, laserY, catX, catY, laserTravel;

void showMessage(const char *text) {
  message = text;
  messageAt = millis();
}

uint32_t readClock() {
  if (!rtcReady || !rtc.isClockIntegrityGuaranteed()) {
    return 0;
  }
  auto date = rtc.getDateTime();
  if (date.getYear() < 2026 || date.getYear() > 2099 ||
      date.getMonth() < 1 || date.getMonth() > 12 ||
      date.getDay() < 1 || date.getDay() > 31 ||
      date.getHour() > 23 || date.getMinute() > 59 || date.getSecond() > 59) {
    return 0;
  }
  auto calendar = date.toUnixTime();
  calendar.tm_isdst = 0;
  return static_cast<uint32_t>(mktime(&calendar));
}

bool saveCare(const cler::Care &updated) {
  if (!storageReady || storage.putBytes("care-v1", &updated, sizeof(updated)) != sizeof(updated)) {
    showMessage("Couldn't save Cler's progress");
    return false;
  }
  care = updated;
  return true;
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

lv_obj_t *labelAt(lv_obj_t *parent, const char *text, int y) {
  lv_obj_t *label = lv_label_create(parent);
  lv_label_set_text(label, text);
  lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
  return label;
}

lv_obj_t *makeButton(lv_obj_t *parent, const char *text, int x, int y, int width,
                     lv_event_cb_t callback, void *data = nullptr) {
  lv_obj_t *button = lv_btn_create(parent);
  lv_obj_set_size(button, width, 58);
  lv_obj_align(button, LV_ALIGN_TOP_MID, x, y);
  lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, data);
  lv_obj_t *label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_center(label);
  return button;
}

lv_obj_t *makeScreen() {
  lv_obj_t *screen = lv_obj_create(nullptr);
  lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, lv_color_hex(0x142331), 0);
  lv_obj_set_style_text_color(screen, lv_color_hex(0xF4F5EA), 0);
  lv_obj_set_style_text_font(screen, &lv_font_montserrat_24, 0);
  return screen;
}

void refreshHome() {
  const bool clockValid = nowSeconds && care.clockSetAt;
  const int hunger = clockValid ? cler::hunger(care, nowSeconds) : 0;
  const bool treat = clockValid && cler::wantsTreat(care, nowSeconds);
  const auto available = cler::nextMeal(care);

  if (clockValid) {
    lv_label_set_text_fmt(clockLabel, "%02u:%02u", static_cast<unsigned>((nowSeconds / 3600) % 24),
                          static_cast<unsigned>((nowSeconds / 60) % 60));
  } else {
    lv_label_set_text(clockLabel, "--:--");
  }
  lv_label_set_text_fmt(stats, "Hunger %d%%   Mood %d%%   Weight %d%%",
                        hunger, static_cast<int>(care.mood), static_cast<int>(care.weight));
  lv_bar_set_value(hungerBar, hunger, LV_ANIM_OFF);
  lv_label_set_text(lv_obj_get_child(feedButton, 0), treat ? "Treat" : "Feed");

  const lv_img_dsc_t *sprite = happy ? &mochiFed :
                              (hunger >= 60 || care.mood < 40 ? &mochiHungry : &mochiIdle);
  if (lv_img_get_src(pet) != sprite) {
    lv_img_set_src(pet, sprite);
  }
  if (message && millis() - messageAt < 10000) {
    lv_label_set_text(status, message);
  } else if (!clockValid) {
    lv_label_set_text(status, "Set the clock to feed or sleep");
  } else if (treat) {
    lv_label_set_text(status, "Cler wants a treat");
  } else if (nowSeconds < available) {
    uint32_t minutes = (available - nowSeconds + 59) / 60;
    lv_label_set_text_fmt(status, "Next meal in %uh %02um", static_cast<unsigned>(minutes / 60),
                          static_cast<unsigned>(minutes % 60));
  } else {
    lv_label_set_text(status, hunger >= 60 ? "Cler is hungry" : "Meal available");
  }
}

void feedPet(lv_event_t *) {
  showMessage(nullptr);
  if (!nowSeconds || !care.clockSetAt) {
    refreshHome();
    return;
  }
  cler::Care updated = care;
  if (cler::wantsTreat(care, nowSeconds)) {
    cler::giveTreat(updated);
    if (saveCare(updated)) {
      happy = true;
      happyAt = millis();
      showMessage("Cler enjoyed her treat");
    }
  } else if (nowSeconds >= cler::nextMeal(care)) {
    const uint32_t treatDelay = random(3) ? random(30 * 60, 90 * 60) : 0;
    cler::feed(updated, nowSeconds, treatDelay);
    if (saveCare(updated)) {
      happy = false;
      showMessage("Cler ate her meal");
    }
  }
  refreshHome();
}

void sleepCler(lv_event_t *) {
  if (!nowSeconds || !care.clockSetAt) {
    showMessage("Set the clock before sleep");
    refreshHome();
    return;
  }
  if (!powerReady) {
    showMessage("Power controller unavailable");
    refreshHome();
    return;
  }

  cler::Care updated = care;
  updated.sleepAt = nowSeconds;
  if (!saveCare(updated)) {
    refreshHome();
    return;
  }

  if (!power.isVbusIn()) {
    showMessage("Sleeping. Wake with PWR");
    refreshHome();
    lv_refr_now(nullptr);
    delay(600);
    power.shutdown();
    delay(400);
  }

  // Keep USB-powered sleep predictable and use the side key to wake.
  if (esp_sleep_enable_ext0_wakeup(GPIO_NUM_18, 0) == ESP_OK) {
    rtc_gpio_pullup_en(GPIO_NUM_18);
    rtc_gpio_pulldown_dis(GPIO_NUM_18);
    showMessage("Sleeping. Wake with GPIO18");
    refreshHome();
    lv_refr_now(nullptr);
    delay(700);
    display.displayOff();
    esp_deep_sleep_start();
  }

  updated.sleepAt = 0;
  if (saveCare(updated)) {
    showMessage("Couldn't power off");
  }
  refreshHome();
}

void closeActivity(lv_event_t *) {
  game = Game::None;
  lv_scr_load(home);
  lv_obj_del_async(activity);
  activity = nullptr;
  refreshHome();
}

void rubCler(lv_event_t *) {
  if (millis() - gameStarted < rubDuration) {
    ++rubs;
  }
}

void startGame(lv_event_t *event) {
  const bool laser = lv_event_get_user_data(event) != nullptr;
  if (laser && !imuReady) {
    lv_label_set_text(gameLabel, "Motion sensor unavailable");
    return;
  }
  lv_obj_clean(activity);
  game = laser ? Game::Laser : Game::Rubs;
  gameStarted = lastMotion = millis();
  rubs = 0;
  laserTravel = 0;
  gameLabel = labelAt(activity, "", 25);
  makeButton(activity, "Back", 0, 403, 128, closeActivity);
  if (laser) {
    labelAt(activity, "Tilt to move the laser", 65);
    chasingCat = lv_img_create(activity);
    lv_img_set_src(chasingCat, &mochiIdle);
    laserDot = lv_obj_create(activity);
    lv_obj_remove_style_all(laserDot);
    lv_obj_set_size(laserDot, 16, 16);
    lv_obj_set_style_radius(laserDot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(laserDot, lv_color_hex(0xFF555E), 0);
    lv_obj_set_style_bg_opa(laserDot, LV_OPA_COVER, 0);
    laserX = 335;
    laserY = 220;
    catX = 75;
    catY = 130;
  } else {
    labelAt(activity, "Tap 10 times in 5 seconds", 65);
    makeButton(activity, "Rub belly", 0, 181, 230, rubCler);
  }
}

void chooseGame(lv_event_t *) {
  activity = makeScreen();
  gameLabel = labelAt(activity, "Play with Cler", 35);
  makeButton(activity, "Belly rubs", 0, 134, 240, startGame);
  makeButton(activity, "Laser pointer", 0, 216, 240, startGame, &imu);
  makeButton(activity, "Back", 0, 403, 128, closeActivity);
  lv_scr_load(activity);
}

void updateGame(uint32_t now) {
  if (game == Game::None || now - lastMotion < 33) {
    return;
  }
  const uint32_t elapsed = now - gameStarted;
  const uint32_t duration = game == Game::Laser ? laserDuration : rubDuration;
  if (elapsed >= duration) {
    const bool laser = game == Game::Laser;
    showMessage(laser ? "Tilt to move the laser next time" : "Try for 10 rubs next time");
    if (laser ? laserTravel >= 100 : rubs >= 10) {
      cler::Care updated = care;
      cler::exercise(updated);
      if (saveCare(updated)) {
        showMessage("Cler got her exercise");
        happyAt = now;
        happy = true;
      }
    }
    closeActivity(nullptr);
    return;
  }
  const unsigned seconds = (duration - elapsed + 999) / 1000;
  if (game == Game::Rubs) {
    lv_label_set_text_fmt(gameLabel, "%us   %d rubs", seconds, rubs);
  } else {
    IMUdata acceleration;
    if (imu.getAccelerometer(acceleration.x, acceleration.y, acceleration.z)) {
      const float dx = fabsf(acceleration.x) > 0.08f ? acceleration.x : 0;
      const float dy = fabsf(acceleration.y) > 0.08f ? acceleration.y : 0;
      const float nextX = std::clamp(laserX + dx * 18, 16.0f, 448.0f);
      const float nextY = std::clamp(laserY + dy * 18, 105.0f, 370.0f);
      laserTravel += fabsf(nextX - laserX) + fabsf(nextY - laserY);
      laserX = nextX;
      laserY = nextY;
    }
    catX += (std::clamp(laserX - 110, 0.0f, 260.0f) - catX) * 0.055f;
    catY += (std::clamp(laserY - 105, 104.0f, 218.0f) - catY) * 0.055f;
    lv_obj_set_pos(laserDot, static_cast<int>(laserX), static_cast<int>(laserY));
    lv_obj_set_pos(chasingCat, static_cast<int>(catX), static_cast<int>(catY));
    lv_label_set_text_fmt(gameLabel, "%us", seconds);
  }
  lastMotion = now;
}

void setClock(lv_event_t *) {
  if (!rtcReady) {
    lv_label_set_text(gameLabel, "Clock chip unavailable");
    return;
  }
  // Only the local time of day is displayed. The date supplies a continuous day count.
  rtc.setDateTime(2026, 1, 1, lv_roller_get_selected(clockHours),
                  lv_roller_get_selected(clockMinutes), 0);
  nowSeconds = readClock();
  if (!nowSeconds) {
    lv_label_set_text(gameLabel, "Couldn't set the clock");
    return;
  }

  cler::Care updated;
  updated.clockSetAt = updated.awakeSince = nowSeconds;
  updated.mood = care.mood;
  updated.weight = care.weight;
  if (!saveCare(updated)) {
    lv_label_set_text(gameLabel, message);
    return;
  }
  showMessage(nullptr);
  closeActivity(nullptr);
}

void showClockSetup() {
  activity = makeScreen();
  gameLabel = labelAt(activity, "Set local time (24-hour)", 45);
  String options;
  for (int i = 0; i < 60; ++i) {
    if (i) {
      options += '\n';
    }
    if (i < 10) {
      options += '0';
    }
    options += i;
  }

  clockMinutes = lv_roller_create(activity);
  lv_roller_set_options(clockMinutes, options.c_str(), LV_ROLLER_MODE_NORMAL);
  lv_obj_align(clockMinutes, LV_ALIGN_TOP_MID, 64, 130);
  clockHours = lv_roller_create(activity);
  options.remove(3 * 24 - 1);
  lv_roller_set_options(clockHours, options.c_str(), LV_ROLLER_MODE_NORMAL);
  lv_obj_align(clockHours, LV_ALIGN_TOP_MID, -64, 130);
  lv_roller_set_visible_row_count(clockHours, 3);
  lv_roller_set_visible_row_count(clockMinutes, 3);
  lv_roller_set_selected(clockHours, 12, LV_ANIM_OFF);
  makeButton(activity, "Save time", 0, 325, 200, setClock);
  lv_scr_load(activity);
}

void createInterface() {
  home = makeScreen();
  labelAt(home, "Cler", 22);
  clockLabel = labelAt(home, "--:--", 55);
  pet = lv_img_create(home);
  lv_obj_align(pet, LV_ALIGN_TOP_MID, 0, 83);
  stats = labelAt(home, "", 265);

  hungerBar = lv_bar_create(home);
  lv_obj_set_size(hungerBar, 360, 12);
  lv_obj_align(hungerBar, LV_ALIGN_TOP_MID, 0, 307);
  lv_obj_set_style_bg_color(hungerBar, lv_color_hex(0x324659), LV_PART_MAIN);
  lv_obj_set_style_bg_color(hungerBar, lv_color_hex(0xFFD487), LV_PART_INDICATOR);
  status = labelAt(home, "", 340);

  feedButton = makeButton(home, "Feed", -145, 395, 130, feedPet);
  makeButton(home, "Play", 0, 395, 130, chooseGame);
  makeButton(home, "Sleep", 145, 395, 130, sleepCler);

  // Give the image its dimensions before centering it on first render.
  lv_img_set_src(pet, &mochiIdle);
  lv_scr_load(home);
  refreshHome();
  if (!nowSeconds || !care.clockSetAt) {
    showClockSetup();
  }
}

void setup() {
  Serial.begin(115200);
  touch.setPins(TP_RST, TP_INT);
  const bool touchReady = touch.begin(Wire, CST92XX_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  touch.setMaxCoordinates(LCD_WIDTH, LCD_HEIGHT);
  touch.setSwapXY(true);
  touch.setMirrorXY(true, false);

  storageReady = storage.begin("cler", false);
  if (storageReady && storage.getBytesLength("care-v1") == sizeof(care)) {
    storage.getBytes("care-v1", &care, sizeof(care));
  }
  rtcReady = rtc.begin(Wire, IIC_SDA, IIC_SCL);
  powerReady = power.begin(Wire, AXP2101_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  imuReady = imu.begin(Wire, QMI8658_L_SLAVE_ADDRESS, IIC_SDA, IIC_SCL);
  if (imuReady) {
    imu.configAccelerometer(SensorQMI8658::ACC_RANGE_4G,
                            SensorQMI8658::ACC_ODR_125Hz, SensorQMI8658::LPF_MODE_0);
    imu.enableAccelerometer();
  }
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    rtc_gpio_deinit(GPIO_NUM_18);
  }
  pinMode(18, INPUT_PULLUP);
  nowSeconds = readClock();
  const auto latest = std::max(care.awakeSince, std::max(care.sleepAt, care.meals[0]));
  if (nowSeconds < latest) {
    nowSeconds = 0;
  }
  if (nowSeconds && care.sleepAt) {
    cler::Care updated = care;
    const uint32_t slept = cler::wake(updated, nowSeconds);
    if (saveCare(updated)) {
      snprintf(wakeMessage, sizeof(wakeMessage), "Slept %uh %02um%s", static_cast<unsigned>(slept / cler::hour),
               static_cast<unsigned>((slept / 60) % 60), slept < cler::hour ? "   |   Woke too soon" : "");
      showMessage(wakeMessage);
    }
  }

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
  lastFrame = lastClockRead = millis();
}

void loop() {
  if (!pet) {
    delay(100);
    return;
  }

  const uint32_t now = millis();
  lv_tick_inc(now - lastFrame);
  lastFrame = now;
  if (care.clockSetAt && now - lastClockRead >= 1000) {
    lastClockRead = now;
    const auto clock = readClock();
    if (clock && clock >= std::max(care.awakeSince, care.meals[0])) {
      const bool wasTreat = cler::wantsTreat(care, nowSeconds);
      nowSeconds = clock;
      if (!wasTreat && cler::wantsTreat(care, nowSeconds)) {
        showMessage(nullptr);
      }
    } else {
      nowSeconds = 0;
      if (!activity) {
        showClockSetup();
      }
    }
    refreshHome();
  }
  if (happy && now - happyAt >= 1500) {
    happy = false;
    refreshHome();
  }
  updateGame(now);
  lv_timer_handler();
  delay(5);
}
