#pragma once
#include "Cycle.h"

// [TIVTC24P6] The part of TDecimate that decides which frame of a cycle to drop,
// with the settings of TDecimate(mode=1). Holds no state from one cycle to the next.
struct Decider
{
  static constexpr int mode = 1, cycle = 5, cycleR = 1, hybrid = 0, vfrDec = 1;
  static constexpr bool noblend = true;
  static constexpr double dupThresh = (double)1.1f;

  bool needPrevious = false; // gave up: the previous cycle must be decided first

  void findDupStrings(Cycle &p, Cycle &c, Cycle &n, IScriptEnvironment *env);
private:
  bool checkForObviousDecFrame(Cycle &p, Cycle &c, Cycle &n);
  int checkForD2VDecFrame(Cycle &p, Cycle &c, Cycle &n);
  bool checkForTwoDropLongestString(Cycle &p, Cycle &c, Cycle &n);
  bool checkMatchDup(int mp, int mc);
};
