#pragma once

#include <algorithm>
#include <cstdint>

namespace cler {
constexpr uint32_t hour = 3600;
constexpr uint32_t day = 24 * hour;
constexpr uint32_t mealGap = 2 * hour;
constexpr int idealWeight = 100;

struct Care {
  uint32_t clockSetAt = 0;
  uint32_t meals[4] = {};
  uint32_t treatAt = 0;
  uint32_t sleepAt = 0;
  uint32_t awakeSince = 0;
  int32_t mood = 70;
  int32_t weight = idealWeight;
};

inline int hunger(const Care &care, uint32_t now) {
  const auto since = care.meals[0] ? care.meals[0] : care.clockSetAt;
  const int start = care.meals[0] ? 0 : 25;
  return std::min(100, start + static_cast<int>((now - since) / 300));
}

inline uint32_t nextMeal(const Care &care) {
  return std::max(care.meals[0] ? care.meals[0] + mealGap : 0,
                  care.meals[3] ? care.meals[3] + day : 0);
}

inline bool wantsTreat(const Care &care, uint32_t now) {
  return care.treatAt && now >= care.treatAt && now - care.treatAt < 30 * 60 &&
         now < nextMeal(care);
}

inline void changeMood(Care &care, int change) {
  care.mood = std::clamp<int32_t>(care.mood + change, 0, 100);
}

inline void feed(Care &care, uint32_t now, uint32_t treatDelay) {
  for (int i = 3; i > 0; --i) {
    care.meals[i] = care.meals[i - 1];
  }
  care.meals[0] = now;
  care.treatAt = treatDelay ? now + treatDelay : 0;
  care.weight += (care.weight < idealWeight) - (care.weight > idealWeight);
  changeMood(care, -3);
}

inline void giveTreat(Care &care) {
  care.treatAt = 0;
  care.weight = std::min<int32_t>(150, care.weight + 2);
  changeMood(care, 8);
}

inline void exercise(Care &care) {
  care.weight = std::max<int32_t>(idealWeight, care.weight - 2);
  changeMood(care, 10);
}

inline uint32_t wake(Care &care, uint32_t now) {
  const uint32_t slept = now - care.sleepAt;
  changeMood(care, slept < hour ? -10 : static_cast<int>(std::min<uint32_t>(slept / hour, 8)) * 3);
  care.sleepAt = 0;
  care.awakeSince = now;
  return slept;
}
}  // namespace cler
