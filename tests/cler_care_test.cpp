#include "ClerCare.h"
#include <cassert>

int main() {
  using namespace cler;
  Care care;
  const uint32_t firstMeal = 4 * day + 23 * hour;
  care.clockSetAt = firstMeal - hour;
  assert(hunger(care, firstMeal) == 37);
  feed(care, firstMeal, hour);
  const auto nextDay = firstMeal + hour;
  assert(nextMeal(care) == nextDay + hour);
  assert(!wantsTreat(care, nextDay - 1));
  assert(wantsTreat(care, nextDay));
  assert(!wantsTreat(care, nextDay + 1800));
  const auto beforeTreatMood = care.mood;
  giveTreat(care);
  assert(care.weight == 102 && care.mood > beforeTreatMood);
  assert(!wantsTreat(care, nextDay));
  feed(care, firstMeal + 2 * hour, 0);
  assert(care.weight == 101 && care.mood == beforeTreatMood + 5);
  feed(care, firstMeal + 4 * hour, 0);
  feed(care, firstMeal + 6 * hour, 0);
  assert(nextMeal(care) == firstMeal + day);
  assert(hunger(care, firstMeal + 12 * hour) == 72);
  care.weight = 105;
  exercise(care);
  assert(care.weight == 103);
  care.mood = 50;
  care.sleepAt = firstMeal + 7 * hour;
  assert(wake(care, care.sleepAt + hour - 1) == hour - 1);
  assert(care.mood == 40 && care.sleepAt == 0);
  care.sleepAt = firstMeal + 8 * hour;
  assert(wake(care, care.sleepAt + hour) == hour);
  assert(care.mood == 43 && care.sleepAt == 0);
  care.sleepAt = firstMeal + day;
  assert(wake(care, care.sleepAt + 8 * hour) == 8 * hour);
  assert(care.mood == 67 && care.sleepAt == 0);
}
