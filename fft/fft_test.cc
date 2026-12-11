#include "fft.h"

#include <cmath>
#include <complex>
#include <cstddef>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/strings/str_format.h"
#include "absl/types/span.h"
#include "array_layout.h"

namespace security::fft {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::StatusIs;
using testing::DoubleNear;
using testing::FloatNear;
using testing::HasSubstr;
using testing::Pointwise;

constexpr float kTolerance = 1e-5f;

std::string ToString(const std::complex<double>& value) {
  return absl::StrFormat("%.12g+%.12gj", value.real(), value.imag());
}

MATCHER_P2(ComplexNear, expected, max_abs_error,
           "is near " + ToString(expected)) {
  std::complex<double> error = arg - expected;
  return std::abs(std::real(error)) < max_abs_error &&
         std::abs(std::imag(error)) < max_abs_error;
}

MATCHER_P(ComplexNear, max_abs_error, "") {
  const auto& a = ::testing::get<0>(arg);
  const auto& b = ::testing::get<1>(arg);
  return ::testing::ExplainMatchResult(ComplexNear(b, max_abs_error), a,
                                       result_listener);
}

// Test Fft/Ifft (Complex to Complex)

TEST(FftTest, Fft_1d_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<double>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<double>> result(5, {0, 0});
  FftPlan<double, 1> plan({5});
  ASSERT_THAT(Fft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Fft_1d_f32) {
  std::vector<std::complex<float>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<float>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<float>> result(5, {0, 0});
  FftPlan<float, 1> plan({5});
  ASSERT_THAT(Fft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Fft_2d_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}, {6.0, 6.0}};
  std::vector<std::complex<double>> expected = {
      {21, 21},
      {-4.732050807568877, -1.267949192431123},
      {-1.267949192431123, -4.732050807568877},
      {-9, -9},
      {0, 0},
      {0, 0}};
  std::vector<std::complex<double>> result(6, {0, 0});
  FftPlan<double, 2> plan({2, 3});
  ASSERT_THAT(Fft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Ifft_1d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<double>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<double>> result(5, {0, 0});
  FftPlan<double, 1> handler({5});
  ASSERT_THAT(Ifft(absl::MakeConstSpan(input), absl::MakeSpan(result), handler),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Ifft_2d_f64) {
  std::vector<std::complex<double>> input = {
      {21, 21},
      {-4.732050807568877, -1.267949192431123},
      {-1.267949192431123, -4.732050807568877},
      {-9, -9},
      {0, 0},
      {0, 0}};
  std::vector<std::complex<double>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}, {6.0, 6.0}};
  std::vector<std::complex<double>> result(6, {0, 0});
  FftPlan<double, 2> plan({2, 3});
  ASSERT_THAT(Ifft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

// Test FftR2c/IfftR2c (Real to Complex / Complex to Real)

TEST(FftTest, FftR2c_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<std::complex<double>> expected = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  size_t n = input.size();
  std::vector<std::complex<double>> result(n / 2 + 1, {0, 0});
  R2cFftPlan<double, 1> plan({n});
  ASSERT_THAT(FftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, FftR2c_1d_f32) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<std::complex<float>> expected = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  size_t n = input.size();
  std::vector<std::complex<float>> result(n / 2 + 1, {0, 0});
  R2cFftPlan<float, 1> plan({n});
  ASSERT_THAT(FftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, FftR2c_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<std::complex<double>> expected = {
      {21, 0}, {-3, 1.732050807568877}, {-9, 0}, {0, 0}};
  // Last dimension gets (n/2+1) size, so we go from size (2, 3) to (2, 2).
  std::vector<std::complex<double>> result(4, {0, 0});
  R2cFftPlan<double, 2> plan({2, 3});
  ASSERT_THAT(FftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, FftR2c_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<std::complex<double>> expected = {{78, 0},
                                                {-6, 0},
                                                {-12, 0},
                                                {0, 0},
                                                {-24, 13.85640646055102},
                                                {0, 0},
                                                {0, 0},
                                                {0, 0},
                                                {-24, -13.85640646055102},
                                                {0, 0},
                                                {0, 0},
                                                {0, 0}};
  // Last dimension gets (n/2+1) size, so we go from (3, 2, 2) to (3, 2, 2).
  std::vector<std::complex<double>> result(12, {0, 0});
  R2cFftPlan<double, 3> plan({3, 2, 2});
  ASSERT_THAT(FftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, IfftR2c_1d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> result(5, 0);
  R2cFftPlan<double, 1> plan({5});
  ASSERT_THAT(IfftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, IfftR2c_1d_f32) {
  std::vector<std::complex<float>> input = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  std::vector<float> expected = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<float> result(5, 0);
  R2cFftPlan<float, 1> plan({5});
  ASSERT_THAT(IfftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(FloatNear(kTolerance), expected));
}

TEST(FftTest, IfftR2c_2d_f64) {
  std::vector<std::complex<double>> input = {
      {21, 0}, {-3, 1.732050807568877}, {-9, 0}, {0, 0}};
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> result(6, 0.0);
  R2cFftPlan<double, 2> plan({2, 3});
  ASSERT_THAT(IfftR2c(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, IfftR2cUsingInputAsScratch_2d_f64) {
  std::vector<std::complex<double>> input = {
      {21, 0}, {-3, 1.732050807568877}, {-9, 0}, {0, 0}};
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> result(6, 0.0);
  R2cFftPlan<double, 2> plan({2, 3});
  ASSERT_THAT(IfftR2cUsingInputAsScratch(absl::MakeSpan(input),
                                         absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, IfftR2c_2d_stride_f64) {
  // clang-format off
  std::vector<std::complex<double>> input = {
      {21, 0}, {999, 999}, {-3, 1.732050807568877}, {999, 999},
      {-9, 0}, {999, 999}, {0, 0}, {999, 999}
  };
  // clang-format on
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> result(6, 0.0);
  R2cFftPlan<double, 2> plan({2, 3});
  std::vector<size_t> inembed = {2, 2};
  std::vector<size_t> onembed = {2, 3};

  ASSERT_THAT(IfftR2c(ArrayLayout(absl::MakeConstSpan(input), inembed, 2),
                      ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, IfftR2c_3d_subarray_f64) {
  // clang-format off
  std::vector<std::complex<double>> input = {
      {78, 0}, {-6, 0}, {999, 999},
      {-12, 0}, {0, 0}, {999, 999},
      {-24, 13.85640646055102}, {0, 0}, {999, 999},
      {0, 0}, {0, 0}, {999, 999},
      {-24, -13.85640646055102}, {0, 0}, {999, 999},
      {0, 0}, {0, 0}, {999, 999}
  };
  // clang-format on
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                                  7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<double> result(12, 0.0);
  R2cFftPlan<double, 3> plan({3, 2, 2});
  std::vector<size_t> inembed = {3, 2, 3};
  std::vector<size_t> onembed = {3, 2, 2};

  ASSERT_THAT(IfftR2c(ArrayLayout(absl::MakeConstSpan(input), inembed, 1),
                      ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

// Test Dct (Real to Real)

TEST(FftTest, Dct1_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {24.0, -6.82842712474618896,
                                  -0.00000000000000178, -1.17157287525381015,
                                  0.0};
  std::vector<double> result(5, 0.0);
  DctPlan<double, 1> plan({5});
  ASSERT_THAT(Dct1(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(DctTest, Dct1_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {28, -4, 0, -12, 0, 0};

  std::vector<double> result(6, 0.0f);
  DctPlan<double, 2> plan({2, 3});

  ASSERT_THAT(Dct1(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, Dct2_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {30, -9.959593139531121, 1.110223024625157e-16,
                                  -0.8980559531591705, 0};
  std::vector<double> result(5, 0.0);
  DctPlan<double, 1> plan({5});
  ASSERT_THAT(Dct2(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(DctTest, Dct2_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {
      84, -13.85640646055102, 8.881784197001252e-16, -25.45584412271571, 0, 0};

  std::vector<double> result(6, 0.0f);
  DctPlan<double, 2> plan({2, 3});

  ASSERT_THAT(Dct2(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, Dct3_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {17.45077999351956, -14.20158303119049, 5,
                                  -3.686960788807822, 0.43776382647876};
  std::vector<double> result(5, 0.0);
  DctPlan<double, 1> plan({5});
  ASSERT_THAT(Dct3(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(DctTest, Dct3_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {33.8536859527846,  -16.31370849898476,
                                  2.430585294677307, -18.92548272250909,
                                  6.313708498984763, -1.358788524952815};

  std::vector<double> result(6, 0.0f);
  DctPlan<double, 2> plan({2, 3});
  ASSERT_THAT(Dct3(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, Dct4_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {14.97831211338172, -14.2763015007382,
                                  7.071067811865476, -6.458721197344004,
                                  5.488378830685996};
  std::vector<double> result(5, 0.0);
  DctPlan<double, 1> plan({5});
  ASSERT_THAT(Dct4(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(DctTest, Dct4_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {25.36861990785066, -18.02924912105777,
                                  11.483230446006,   -28.25092933401037,
                                  13.9623127070997,  -9.510706296573137};

  std::vector<double> result(6, 0.0f);
  DctPlan<double, 2> plan({2, 3});
  ASSERT_THAT(Dct4(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

// Test non-normalized transforms.

TEST(FftTest, Fft_1d_f64_not_normalized) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  // Non-normalized result for the forward FFT is the same as the normalized
  // case.
  std::vector<std::complex<double>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<double>> result(5, {0, 0});
  FftPlan<double, 1> plan({5}, Normalization::kNone);
  ASSERT_THAT(Fft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Ifft_1d_f64_not_normalized) {
  std::vector<std::complex<double>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  // The non-normalized result of the inverse transform is scaled by the length
  // of the array. Note how this is 5x the input of the previous test case.
  std::vector<std::complex<double>> expected = {
      {5.0, 5.0}, {10.0, 10.0}, {15.0, 15.0}, {20.0, 20.0}, {25.0, 25.0}};
  std::vector<std::complex<double>> result(5, {0, 0});
  FftPlan<double, 1> handler({5}, Normalization::kNone);
  ASSERT_THAT(Ifft(absl::MakeConstSpan(input), absl::MakeSpan(result), handler),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Fft_2d_f64_not_normalized) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}, {6.0, 6.0}};
  // Same as the normalized case.
  std::vector<std::complex<double>> expected = {
      {21, 21},
      {-4.732050807568877, -1.267949192431123},
      {-1.267949192431123, -4.732050807568877},
      {-9, -9},
      {0, 0},
      {0, 0}};
  std::vector<std::complex<double>> result(6, {0, 0});
  FftPlan<double, 2> plan({2, 3}, Normalization::kNone);
  ASSERT_THAT(Fft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, Ifft_2d_f64_not_normalized) {
  std::vector<std::complex<double>> input = {
      {21, 21},
      {-4.732050807568877, -1.267949192431123},
      {-1.267949192431123, -4.732050807568877},
      {-9, -9},
      {0, 0},
      {0, 0}};
  // Scaled by 6, the total size of the matrix.
  std::vector<std::complex<double>> expected = {{6.0, 6.0},   {12.0, 12.0},
                                                {18.0, 18.0}, {24.0, 24.0},
                                                {30.0, 30.0}, {36.0, 36.0}};
  std::vector<std::complex<double>> result(6, {0, 0});
  FftPlan<double, 2> plan({2, 3}, Normalization::kNone);
  ASSERT_THAT(Ifft(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

// Test Edge Cases (Error Handling)

TEST(FftTest, SpanSizeMismatch) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> result(4, 0.0);  // Wrong output size
  DctPlan<double, 1> plan({5});
  // Rust wrapper should catch size mismatch and return an error Status instead
  // of crashing
  EXPECT_THAT(Dct1(absl::MakeConstSpan(input), absl::MakeSpan(result), plan),
              StatusIs(absl::StatusCode::kInternal, HasSubstr("ShapeError")));
}

TEST(FftTest, Dct1_advanced_subarray_f64) {
  std::vector<double> input = {1.0, 2.0, 0.0, 3.0, 4.0, 0.0};
  std::vector<double> expected = {10.0, -2.0, -4.0, 0.0};
  std::vector<double> result(4, 0.0);

  DctPlan<double, 2> plan({2, 2});
  std::vector<size_t> inembed = {2, 3};
  std::vector<size_t> onembed = {2, 2};

  ASSERT_THAT(Dct1(ArrayLayout(absl::MakeConstSpan(input), inembed, 1),
                   ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              IsOk());

  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, Dct1_advanced_stride_f64) {
  std::vector<double> input = {1.0, 0.0, 2.0, 0.0, 3.0, 0.0, 4.0, 0.0};
  std::vector<double> expected = {10.0, -2.0, -4.0, 0.0};
  std::vector<double> result(4, 0.0);

  DctPlan<double, 2> plan({2, 2});
  std::vector<size_t> inembed = {2, 2};
  std::vector<size_t> onembed = {2, 2};

  ASSERT_THAT(Dct1(ArrayLayout(absl::MakeConstSpan(input), inembed, 2),
                   ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              IsOk());

  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(FftTest, Fft_advanced_stride_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {0.0, 0.0}, {2.0, 2.0}, {0.0, 0.0}};
  std::vector<std::complex<double>> expected = {{3.0, 3.0}, {-1.0, -1.0}};
  std::vector<std::complex<double>> result(2, {0, 0});

  FftPlan<double, 1> plan({2});
  std::vector<size_t> inembed = {2};
  std::vector<size_t> onembed = {2};

  ASSERT_THAT(Fft(ArrayLayout(absl::MakeConstSpan(input), inembed, 2),
                  ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              IsOk());

  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(FftTest, ArrayLayoutStrideOverflowReturnsError) {
  std::vector<double> input(4, 1.0);
  std::vector<double> result(4, 0.0);

  DctPlan<double, 2> plan({2, 2});
  std::vector<size_t> inembed = {2, static_cast<size_t>(-1)};
  std::vector<size_t> onembed = {2, 2};

  EXPECT_THAT(Dct1(ArrayLayout(absl::MakeConstSpan(input), inembed, 2),
                   ArrayLayout(absl::MakeSpan(result), onembed, 1), plan),
              StatusIs(absl::StatusCode::kInternal));
}

}  // namespace
}  // namespace security::fft
