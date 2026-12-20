#include <gtest/gtest.h>

#include "engine/rounding.hpp"

using slipstream::engine::div_round_half_even;

TEST(Rounding, NearestWhenNotATie) {
  EXPECT_EQ(div_round_half_even(1, 3), 0);    // 0.33
  EXPECT_EQ(div_round_half_even(2, 3), 1);    // 0.67
  EXPECT_EQ(div_round_half_even(-2, 3), -1);  // -0.67
  EXPECT_EQ(div_round_half_even(10, 5), 2);   // exact
  EXPECT_EQ(div_round_half_even(0, 7), 0);
}

TEST(Rounding, TiesGoToTheEvenNeighbour) {
  EXPECT_EQ(div_round_half_even(5, 2), 2);    // 2.5 -> 2
  EXPECT_EQ(div_round_half_even(7, 2), 4);    // 3.5 -> 4
  EXPECT_EQ(div_round_half_even(1, 2), 0);    // 0.5 -> 0
  EXPECT_EQ(div_round_half_even(-5, 2), -2);  // -2.5 -> -2
  EXPECT_EQ(div_round_half_even(-7, 2), -4);  // -3.5 -> -4
}

// Why ties-to-even: summing many rounded ties doesn't drift.
TEST(Rounding, TiesDoNotBiasASum) {
  long long half_even_sum = 0;
  long long exact_twice = 0;
  for (int n = 1; n <= 2001; n += 2) {  // n/2 is always an exact tie
    half_even_sum += static_cast<long long>(div_round_half_even(n, 2));
    exact_twice += n;
  }
  // rounding error of the whole sum stays under one unit
  EXPECT_LE(std::abs(half_even_sum * 2 - exact_twice), 2);
}
