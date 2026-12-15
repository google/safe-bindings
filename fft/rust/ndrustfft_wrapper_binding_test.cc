#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/status/status.h"
#include "absl/status/status_matchers.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "absl/strings/string_view.h"
#include "absl/types/span.h"
#include "support/rs_std/result.h"
#include "support/rs_std/slice_ref.h"
#include "support/rs_std/unit.h"
#include "support/rs_std/vec.h"
#include "crubit/rust.h"

namespace rust {
namespace {

using ::absl_testing::IsOk;
using ::absl_testing::IsOkAndHolds;
using rs_std::SliceRef;
using testing::DoubleNear;
using testing::FloatNear;
using testing::Pointwise;

// Tolerance for floating point comparisons. We use the same tolerance for both
// f32 and f64, just to check that the results are close to the expected values.
// The idea is to check that we're computing the right function and interpreting
// buffer dimensions correctly, not to check the actual numerical accuracy of
// the implementation.
constexpr float kTolerance = 1e-5f;

// Helpers to cast to the wrapper types used by the binding.
template <typename NumWrapper, typename Num>
absl::Span<NumWrapper> ToSpan(std::vector<Num>& v) {
  return absl::MakeSpan(reinterpret_cast<NumWrapper*>(v.data()), v.size());
}

template <typename NumWrapper, typename Num>
absl::Span<const NumWrapper> ToConstSpan(const std::vector<Num>& v) {
  return absl::MakeConstSpan(reinterpret_cast<const NumWrapper*>(v.data()),
                             v.size());
}

// Complex number matcher.

std::string ToString(const std::complex<double>& value) {
  return absl::StrFormat("%.12g+%.12gj", value.real(), value.imag());
}

// Check that a complex value is within kTolerance of expected value.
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

// Helper to convert Result to absl::Status so we can check transform
// results with the usual status matchers.
absl::Status ToStatus(
    const rs_std::Result<rs_std::unit_t, rs_std::Vec<uint8_t>>& result) {
  if (result.has_value()) {
    return absl::OkStatus();
  }
  const rs_std::Vec<uint8_t>& err = result.err();
  return absl::InternalError(
      absl::string_view(reinterpret_cast<const char*>(err.data()), err.size()));
}

// Generic transform functions to avoid repeating boilerplate like handler
// creation and Span creation in all test cases. They assume we're transforming
// a contiguous array with the same shape as the transform.

template <typename Handler, typename InputType, typename OutputType>
using TransformFunc =
    std::function<rs_std::Result<rs_std::unit_t, rs_std::Vec<uint8_t>>(
        SliceRef<const size_t> shape, SliceRef<const InputType> input,
        SliceRef<const size_t> inembed, size_t istride,
        SliceRef<OutputType> output, SliceRef<const size_t> onembed,
        size_t ostride, const Handler& handler, size_t axis)>;

template <typename Handler, typename InputType, typename OutputType,
          typename Num>
absl::StatusOr<std::vector<Num>> Transform(
    TransformFunc<Handler, InputType, OutputType> f,
    absl::Span<const size_t> shape, std::vector<Num> in, size_t axis) {
  std::vector<Num> out(in.size(), 0);
  auto handler = Handler::new_(shape[axis]);
  auto status = ToStatus(f(shape, ToConstSpan<InputType>(in), shape, 1,
                           ToSpan<OutputType>(out), shape, 1, handler, axis));
  if (!status.ok()) return status;
  return out;
}

template <typename Handler, typename InOutType>
using TransformInPlaceFunc =
    std::function<rs_std::Result<rs_std::unit_t, rs_std::Vec<uint8_t>>(
        SliceRef<const size_t> shape, SliceRef<InOutType> inout,
        SliceRef<const size_t> nembed, size_t stride, const Handler& handler,
        size_t axis)>;

template <typename Handler, typename InOutType, typename Num>
absl::Status TransformInPlace(TransformInPlaceFunc<Handler, InOutType> f,
                              absl::Span<const size_t> shape,
                              std::vector<Num>& inout, size_t axis) {
  auto handler = Handler::new_(shape[axis]);
  return ToStatus(f(shape, ToSpan<InOutType>(inout), shape, 1, handler, axis));
}

// dct1 test cases

TEST(NdRustFftWrapperTest, dct1_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {24.0, -6.82842712474618896,
                                  -0.00000000000000178, -1.17157287525381015,
                                  0.0};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct1_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct1_1d_f64_inplace) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {24.0, -6.82842712474618896,
                                  -0.00000000000000178, -1.17157287525381015,
                                  0.0};
  auto status =
      TransformInPlace<DctHandlerF64, RealF64>(dct1_f64_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct1_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {5.0, 7.0, 9.0, -3.0, -3.0, -3.0};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct1_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct1_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<double> expected = {20.0, 24.0, 28.0, 32.0, -8.0, -8.0,
                                  -8.0, -8.0, 0.0,  0.0,  0.0,  0.0};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct1_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct1_1d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
  std::vector<float> expected = {24.0, -6.82842712474618896,
                                 -0.00000000000000178, -1.17157287525381015,
                                 0.0};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct1_f32, {5}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct1_1d_f32_inplace) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<float> expected = {24.0, -6.82842712474618896,
                                 -0.00000000000000178, -1.17157287525381015,
                                 0.0};
  auto status =
      TransformInPlace<DctHandlerF32, RealF32>(dct1_f32_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct1_2d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  std::vector<float> expected = {5.0, 7.0, 9.0, -3.0, -3.0, -3.0};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct1_f32, {2, 3}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct1_3d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f,  5.0f,  6.0f,
                              7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f};
  std::vector<float> expected = {20.0, 24.0, 28.0, 32.0, -8.0, -8.0,
                                 -8.0, -8.0, 0.0,  0.0,  0.0,  0.0};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct1_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

// dct2 test cases

TEST(NdRustFftWrapperTest, dct2_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {30, -9.9595931395311208,
                                  1.1102230246251565e-16,
                                  -8.9805595315917053e-01, 0};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct2_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct2_1d_f64_inplace) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {30, -9.9595931395311208,
                                  1.1102230246251565e-16,
                                  -8.9805595315917053e-01, 0};
  auto status =
      TransformInPlace<DctHandlerF64, RealF64>(dct2_f64_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct2_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {10.0,
                                  14.0,
                                  18.0,
                                  -4.24264068711928566,
                                  -4.24264068711928566,
                                  -4.24264068711928566};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct2_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct2_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<double> expected = {30.0,
                                  36.0,
                                  42.0,
                                  48.0,
                                  -13.85640646055101932,
                                  -13.85640646055101932,
                                  -13.85640646055101932,
                                  -13.85640646055101932,
                                  0.0,
                                  0.0,
                                  0.0,
                                  0.0};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct2_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct2_1d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
  std::vector<float> expected = {30, -9.9595931395311208,
                                 1.1102230246251565e-16,
                                 -8.9805595315917053e-01, 0};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct2_f32, {5}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct2_1d_f32_inplace) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<float> expected = {30, -9.9595931395311208,
                                 1.1102230246251565e-16,
                                 -8.9805595315917053e-01, 0};
  auto status =
      TransformInPlace<DctHandlerF32, RealF32>(dct2_f32_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct2_2d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  std::vector<float> expected = {10.0,
                                 14.0,
                                 18.0,
                                 -4.24264068711928566,
                                 -4.24264068711928566,
                                 -4.24264068711928566};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct2_f32, {2, 3}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct2_3d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f,  5.0f,  6.0f,
                              7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f};
  std::vector<float> expected = {30.0,
                                 36.0,
                                 42.0,
                                 48.0,
                                 -13.85640646055101932,
                                 -13.85640646055101932,
                                 -13.85640646055101932,
                                 -13.85640646055101932,
                                 0.0,
                                 0.0,
                                 0.0,
                                 0.0};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct2_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

// dct3 test cases

TEST(NdRustFftWrapperTest, dct3_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {17.45077999351956066, -14.20158303119049492,
                                  5.00000000000000089, -3.68696078880782263,
                                  0.43776382647876044};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct3_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct3_1d_f64_inplace) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {17.45077999351956066, -14.20158303119049492,
                                  5.00000000000000089, -3.68696078880782263,
                                  0.43776382647876044};
  auto status =
      TransformInPlace<DctHandlerF64, RealF64>(dct3_f64_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct3_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {6.65685424949238058,  9.07106781186547551,
                                  11.48528137423857132, -4.65685424949238058,
                                  -5.07106781186547551, -5.48528137423857132};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct3_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct3_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<double> expected = {18.66025403784438907,
                                  22.39230484541326405,
                                  26.12435565298214257,
                                  29.85640646055102110,
                                  -17.0,
                                  -18.0,
                                  -19.0,
                                  -20.0,
                                  1.33974596215561270,
                                  1.60769515458673595,
                                  1.87564434701785743,
                                  2.14359353944898068};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct3_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct3_1d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
  std::vector<float> expected = {17.45077999351956066, -14.20158303119049492,
                                 5.0, -3.68696078880782263,
                                 0.43776382647876044};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct3_f32, {5}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct3_1d_f32_inplace) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<float> expected = {17.45077999351956066, -14.20158303119049492,
                                 5.00000000000000089, -3.68696078880782263,
                                 0.43776382647876044};
  auto status =
      TransformInPlace<DctHandlerF32, RealF32>(dct3_f32_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct3_2d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  std::vector<float> expected = {6.65685424949238058,  9.07106781186547551,
                                 11.48528137423857132, -4.65685424949238058,
                                 -5.07106781186547551, -5.48528137423857132};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct3_f32, {2, 3}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct3_3d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f,  5.0f,  6.0f,
                              7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f};
  std::vector<float> expected = {18.66025403784438907,
                                 22.39230484541326405,
                                 26.12435565298214257,
                                 29.85640646055102110,
                                 -17.0,
                                 -18.0,
                                 -19.0,
                                 -20.0,
                                 1.33974596215561270,
                                 1.60769515458673595,
                                 1.87564434701785743,
                                 2.14359353944898068};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct3_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

// dct4 test cases

TEST(NdRustFftWrapperTest, dct4_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {14.97831211338171720, -14.27630150073819770,
                                  7.07106781186547373, -6.45872119734400485,
                                  5.48837883068599552};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct4_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct4_1d_f64_inplace) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<double> expected = {14.97831211338171720, -14.27630150073819770,
                                  7.07106781186547373, -6.45872119734400485,
                                  5.48837883068599552};
  auto status =
      TransformInPlace<DctHandlerF64, RealF64>(dct4_f64_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct4_2d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<double> expected = {4.90922652394329262,  7.52235245369604577,
                                  10.13547838344879892, -6.62566939536011468,
                                  -7.70806159565250848, -8.79045379594490228};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct4_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct4_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<double> expected = {
      13.66166227628898966,  17.52536558144526424,  21.38906888660153527,
      25.25277219175781340,  -18.38477631085024200, -19.79898987322333781,
      -21.21320343559643362, -22.62741699796952943, 10.83323515154279271,
      11.86851133195287389,  12.90378751236295685,  13.93906369277304158};
  auto result =
      Transform<DctHandlerF64, RealF64, RealF64>(dct4_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(DoubleNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct4_1d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f};
  std::vector<float> expected = {14.97831211338171720, -14.27630150073819770,
                                 7.07106781186547373, -6.45872119734400485,
                                 5.48837883068599552};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct4_f32, {5}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct4_1d_f32_inplace) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<float> expected = {14.97831211338171720, -14.27630150073819770,
                                 7.07106781186547373, -6.45872119734400485,
                                 5.48837883068599552};
  auto status =
      TransformInPlace<DctHandlerF32, RealF32>(dct4_f32_inplace, {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, dct4_2d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  std::vector<float> expected = {4.90922652394329262,  7.52235245369604577,
                                 10.13547838344879892, -6.62566939536011468,
                                 -7.70806159565250848, -8.79045379594490228};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct4_f32, {2, 3}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, dct4_3d_f32) {
  std::vector<float> input = {1.0f, 2.0f, 3.0f, 4.0f,  5.0f,  6.0f,
                              7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f};
  std::vector<float> expected = {
      13.66166227628898966,  17.52536558144526424,  21.38906888660153527,
      25.25277219175781340,  -18.38477631085024200, -19.79898987322333781,
      -21.21320343559643362, -22.62741699796952943, 10.83323515154279271,
      11.86851133195287389,  12.90378751236295685,  13.93906369277304158};
  auto result =
      Transform<DctHandlerF32, RealF32, RealF32>(dct4_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result, IsOkAndHolds(Pointwise(FloatNear(kTolerance), expected)));
}

// fft test cases

TEST(NdRustFftWrapperTest, fft_1d_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<double>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  auto result =
      Transform<FftHandlerF64, ComplexF64, ComplexF64>(fft_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, fft_1d_f64_inplace) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<double>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  auto status = TransformInPlace<FftHandlerF64, ComplexF64>(fft_f64_inplace,
                                                            {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, fft_2d_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}, {6.0, 6.0},
  };
  std::vector<std::complex<double>> expected = {
      {5, 5}, {7, 7}, {9, 9}, {-3, -3}, {-3, -3}, {-3, -3},
  };
  auto result = Transform<FftHandlerF64, ComplexF64, ComplexF64>(
      fft_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, fft_3d_f64) {
  std::vector<std::complex<double>> input = {
      {1.0, 1.0}, {2.0, 2.0},   {3.0, 3.0},   {4.0, 4.0},
      {5.0, 5.0}, {6.0, 6.0},   {7.0, 7.0},   {8.0, 8.0},
      {9.0, 9.0}, {10.0, 10.0}, {11.0, 11.0}, {12.0, 12.0},
  };
  std::vector<std::complex<double>> expected = {
      {15, 15},
      {18, 18},
      {21, 21},
      {24, 24},

      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},

      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
  };
  auto result = Transform<FftHandlerF64, ComplexF64, ComplexF64>(
      fft_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, fft_1d_f32) {
  std::vector<std::complex<float>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0},
  };
  std::vector<std::complex<float>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  auto result =
      Transform<FftHandlerF32, ComplexF32, ComplexF32>(fft_f32, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, fft_1d_f32_inplace) {
  std::vector<std::complex<float>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  std::vector<std::complex<float>> expected = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  auto status = TransformInPlace<FftHandlerF32, ComplexF32>(fft_f32_inplace,
                                                            {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, fft_2d_f32) {
  std::vector<std::complex<float>> input = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}, {6.0, 6.0},
  };
  std::vector<std::complex<float>> expected = {
      {5, 5}, {7, 7}, {9, 9}, {-3, -3}, {-3, -3}, {-3, -3},
  };
  auto result = Transform<FftHandlerF32, ComplexF32, ComplexF32>(
      fft_f32, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, fft_3d_f32) {
  std::vector<std::complex<float>> input = {
      {1.0, 1.0}, {2.0, 2.0},   {3.0, 3.0},   {4.0, 4.0},
      {5.0, 5.0}, {6.0, 6.0},   {7.0, 7.0},   {8.0, 8.0},
      {9.0, 9.0}, {10.0, 10.0}, {11.0, 11.0}, {12.0, 12.0},
  };
  std::vector<std::complex<float>> expected = {
      {15, 15},
      {18, 18},
      {21, 21},
      {24, 24},

      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},

      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
  };
  auto result = Transform<FftHandlerF32, ComplexF32, ComplexF32>(
      fft_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_1d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<double>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  auto result =
      Transform<FftHandlerF64, ComplexF64, ComplexF64>(ifft_f64, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_1d_f64_inplace) {
  std::vector<std::complex<double>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<double>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  auto status = TransformInPlace<FftHandlerF64, ComplexF64>(ifft_f64_inplace,
                                                            {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, ifft_2d_f64) {
  std::vector<std::complex<double>> input = {
      {5, 5}, {7, 7}, {9, 9}, {-3, -3}, {-3, -3}, {-3, -3},
  };
  std::vector<std::complex<double>> expected = {{1, 1}, {2, 2}, {3, 3},
                                                {4, 4}, {5, 5}, {6, 6}};
  auto result = Transform<FftHandlerF64, ComplexF64, ComplexF64>(
      ifft_f64, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_3d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 15},
      {18, 18},
      {21, 21},
      {24, 24},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
  };
  std::vector<std::complex<double>> expected = {
      {1.0, 1.0}, {2.0, 2.0},   {3.0, 3.0},   {4.0, 4.0},
      {5.0, 5.0}, {6.0, 6.0},   {7.0, 7.0},   {8.0, 8.0},
      {9.0, 9.0}, {10.0, 10.0}, {11.0, 11.0}, {12.0, 12.0}};
  auto result = Transform<FftHandlerF64, ComplexF64, ComplexF64>(
      ifft_f64, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_1d_f32) {
  std::vector<std::complex<float>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<float>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  auto result =
      Transform<FftHandlerF32, ComplexF32, ComplexF32>(ifft_f32, {5}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_1d_f32_inplace) {
  std::vector<std::complex<float>> input = {
      {15, 15},
      {-5.940954801177933, 0.9409548011779334},
      {-3.312299240582266, -1.687700759417734},
      {-1.687700759417734, -3.312299240582266},
      {0.9409548011779334, -5.940954801177933},
  };
  std::vector<std::complex<float>> expected = {
      {1.0, 1.0}, {2.0, 2.0}, {3.0, 3.0}, {4.0, 4.0}, {5.0, 5.0}};
  auto status = TransformInPlace<FftHandlerF32, ComplexF32>(ifft_f32_inplace,
                                                            {5}, input, 0);
  ASSERT_THAT(status, IsOk());
  ASSERT_THAT(input, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftWrapperTest, ifft_2d_f32) {
  std::vector<std::complex<float>> input = {
      {5, 5}, {7, 7}, {9, 9}, {-3, -3}, {-3, -3}, {-3, -3},
  };
  std::vector<std::complex<float>> expected = {{1, 1}, {2, 2}, {3, 3},
                                               {4, 4}, {5, 5}, {6, 6}};
  auto result = Transform<FftHandlerF32, ComplexF32, ComplexF32>(
      ifft_f32, {2, 3}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftWrapperTest, ifft_3d_f32) {
  std::vector<std::complex<float>> input = {
      {15, 15},
      {18, 18},
      {21, 21},
      {24, 24},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-9.464101615137752, -2.5358983848622416},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
      {-2.5358983848622416, -9.464101615137752},
  };
  std::vector<std::complex<float>> expected = {
      {1.0, 1.0}, {2.0, 2.0},   {3.0, 3.0},   {4.0, 4.0},
      {5.0, 5.0}, {6.0, 6.0},   {7.0, 7.0},   {8.0, 8.0},
      {9.0, 9.0}, {10.0, 10.0}, {11.0, 11.0}, {12.0, 12.0}};
  auto result = Transform<FftHandlerF32, ComplexF32, ComplexF32>(
      ifft_f32, {3, 2, 2}, input, 0);
  ASSERT_THAT(result,
              IsOkAndHolds(Pointwise(ComplexNear(kTolerance), expected)));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_1d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<std::complex<double>> expected = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  size_t shape[] = {input.size()};
  size_t output_shape[] = {shape[0] / 2 + 1};
  std::vector<std::complex<double>> result(output_shape[0], 0);
  auto handler = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f64(shape, ToConstSpan<RealF64>(input), shape, 1,
                           ToSpan<ComplexF64>(result), output_shape, 1, handler,
                           0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_2d_f64_axis0) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<std::complex<double>> expected = {
      {5, 0}, {7, 0}, {9, 0}, {-3, 0}, {-3, 0}, {-3, 0},
  };
  size_t shape[] = {2, 3};
  size_t output_shape[] = {shape[0] / 2 + 1, shape[1]};
  std::vector<std::complex<double>> result(output_shape[0] * output_shape[1],
                                           0);
  auto handler0 = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f64(shape, ToConstSpan<RealF64>(input), shape, 1,
                           ToSpan<ComplexF64>(result), output_shape, 1,
                           handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_2d_f64_axis1) {
  std::vector<double> input = {0.0,  1.0,  2.0,  3.0,  4.0,  5.0,  6.0,  7.0,
                               8.0,  9.0,  10.0, 11.0, 12.0, 13.0, 14.0, 15.0,
                               16.0, 17.0, 18.0, 19.0, 20.0, 21.0, 22.0, 23.0};
  // (4,6) matrix should turn into (4,4).
  std::vector<std::complex<double>> expected = {
      {15, 0},
      {-2.9999999999999982, 5.19615242270663},
      {-2.999999999999999, 1.7320508075688754},
      {-3, 0},
      {51, 0},
      {-2.9999999999999947, 5.196152422706629},
      {-2.9999999999999982, 1.732050807568874},
      {-3, 0},
      {87, 0},
      {-2.9999999999999893, 5.196152422706627},
      {-2.9999999999999964, 1.7320508075688714},
      {-3, 0},
      {123, 0},
      {-2.999999999999984, 5.196152422706623},
      {-2.9999999999999947, 1.7320508075688679},
      {-3, 0}};
  size_t shape[] = {4, 6};
  size_t output_shape[] = {shape[0], shape[1] / 2 + 1};
  std::vector<std::complex<double>> result(output_shape[0] * output_shape[1],
                                           0);
  auto handler1 = R2cFftHandlerF64::new_(shape[1]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f64(shape, ToConstSpan<RealF64>(input), shape, 1,
                           ToSpan<ComplexF64>(result), output_shape, 1,
                           handler1, 1)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_3d_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                               7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<std::complex<double>> expected = {
      {15, 0},
      {18, 0},
      {21, 0},
      {24, 0},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
  };
  size_t shape[] = {3, 2, 2};
  size_t output_size = (shape[0] / 2 + 1) * shape[1] * shape[2];
  size_t output_shape[] = {shape[0] / 2 + 1, shape[1], shape[2]};
  std::vector<std::complex<double>> result(output_size, 0);
  auto handler0 = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f64(shape, ToConstSpan<RealF64>(input), shape, 1,
                           ToSpan<ComplexF64>(result), output_shape, 1,
                           handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_1d_f32) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0};
  std::vector<std::complex<float>> expected = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  size_t shape[] = {input.size()};
  size_t output_shape[] = {shape[0] / 2 + 1};
  std::vector<std::complex<float>> result(output_shape[0], 0);
  auto handler = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f32(shape, ToConstSpan<RealF32>(input), shape, 1,
                           ToSpan<ComplexF32>(result), output_shape, 1, handler,
                           0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_2d_f32) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  std::vector<std::complex<float>> expected = {
      {5, 0}, {7, 0}, {9, 0}, {-3, 0}, {-3, 0}, {-3, 0},
  };
  size_t shape[] = {2, 3};
  size_t output_shape[] = {shape[0] / 2 + 1, shape[1]};
  std::vector<std::complex<float>> result(output_shape[0] * output_shape[1], 0);
  auto handler0 = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f32(shape, ToConstSpan<RealF32>(input), shape, 1,
                           ToSpan<ComplexF32>(result), output_shape, 1,
                           handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, fft_r2c_3d_f32) {
  std::vector<float> input = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                              7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  std::vector<std::complex<float>> expected = {
      {15, 0},
      {18, 0},
      {21, 0},
      {24, 0},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
  };
  size_t shape[] = {3, 2, 2};
  size_t output_size = (shape[0] / 2 + 1) * shape[1] * shape[2];
  size_t output_shape[] = {shape[0] / 2 + 1, shape[1], shape[2]};
  std::vector<std::complex<float>> result(output_size, 0);
  auto handler0 = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(fft_r2c_f32(shape, ToConstSpan<RealF32>(input), shape, 1,
                           ToSpan<ComplexF32>(result), output_shape, 1,
                           handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_1d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0};
  size_t shape[] = {5};
  size_t input_shape[] = {shape[0] / 2 + 1};
  std::vector<double> result(shape[0], 0);
  auto handler = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f64(shape, ToConstSpan<ComplexF64>(input), input_shape,
                            1, ToSpan<RealF64>(result), shape, 1, handler, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_2d_f64_axis0) {
  std::vector<std::complex<double>> input = {
      {5, 0}, {7, 0}, {9, 0}, {-3, 0}, {-3, 0}, {-3, 0},
  };
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  size_t shape[] = {2, 3};
  size_t input_shape[] = {shape[0] / 2 + 1, shape[1]};
  std::vector<double> result(shape[0] * shape[1], 0);
  auto handler0 = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f64(shape, ToConstSpan<ComplexF64>(input), input_shape,
                            1, ToSpan<RealF64>(result), shape, 1, handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_2d_f64_axis1) {
  std::vector<std::complex<double>> input = {
      {15, 0},
      {-2.9999999999999982, 5.19615242270663},
      {-2.999999999999999, 1.7320508075688754},
      {-3, 0},
      {51, 0},
      {-2.9999999999999947, 5.196152422706629},
      {-2.9999999999999982, 1.732050807568874},
      {-3, 0},
      {87, 0},
      {-2.9999999999999893, 5.196152422706627},
      {-2.9999999999999964, 1.7320508075688714},
      {-3, 0},
      {123, 0},
      {-2.999999999999984, 5.196152422706623},
      {-2.9999999999999947, 1.7320508075688679},
      {-3, 0}};

  // This is the inverse of the fft_r2c_2d_f64_axis1 test case. We go from a
  // (4,4) matrix to (4,6).
  std::vector<double> expected = {
      0.0,  1.0,  2.0,  3.0,  4.0,  5.0,  6.0,  7.0,  8.0,  9.0,  10.0, 11.0,
      12.0, 13.0, 14.0, 15.0, 16.0, 17.0, 18.0, 19.0, 20.0, 21.0, 22.0, 23.0};
  size_t shape[] = {4, 6};
  size_t input_shape[] = {shape[0], shape[1] / 2 + 1};
  std::vector<double> result(shape[0] * shape[1], 0);
  auto handler1 = R2cFftHandlerF64::new_(shape[1]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f64(shape, ToConstSpan<ComplexF64>(input), input_shape,
                            1, ToSpan<RealF64>(result), shape, 1, handler1, 1)),
      IsOk());
  ASSERT_THAT(result, Pointwise(ComplexNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_3d_f64) {
  std::vector<std::complex<double>> input = {
      {15, 0},
      {18, 0},
      {21, 0},
      {24, 0},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
  };
  std::vector<double> expected = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                                  7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  size_t shape[] = {3, 2, 2};
  size_t input_shape[] = {shape[0] / 2 + 1, shape[1], shape[2]};
  std::vector<double> result(shape[0] * shape[1] * shape[2], 0);
  auto handler0 = R2cFftHandlerF64::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f64(shape, ToConstSpan<ComplexF64>(input), input_shape,
                            1, ToSpan<RealF64>(result), shape, 1, handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_1d_f32) {
  std::vector<std::complex<float>> input = {
      {15, 0},
      {-2.499999999999999, 3.440954801177934},
      {-2.499999999999999, 0.8122992405822661},
  };
  std::vector<float> expected = {1.0, 2.0, 3.0, 4.0, 5.0};
  size_t shape[] = {5};
  size_t input_shape[] = {shape[0] / 2 + 1};
  std::vector<float> result(shape[0], 0);
  auto handler = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f32(shape, ToConstSpan<ComplexF32>(input), input_shape,
                            1, ToSpan<RealF32>(result), shape, 1, handler, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_2d_f32) {
  std::vector<std::complex<float>> input = {
      {5, 0}, {7, 0}, {9, 0}, {-3, 0}, {-3, 0}, {-3, 0},
  };
  std::vector<float> expected = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0};
  size_t shape[] = {2, 3};
  size_t input_shape[] = {shape[0] / 2 + 1, shape[1]};
  std::vector<float> result(shape[0] * shape[1], 0);
  auto handler0 = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f32(shape, ToConstSpan<ComplexF32>(input), input_shape,
                            1, ToSpan<RealF32>(result), shape, 1, handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftR2cWrapperTest, ifft_r2c_3d_f32) {
  std::vector<std::complex<float>> input = {
      {15, 0},
      {18, 0},
      {21, 0},
      {24, 0},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
      {-5.9999999999999964, 3.464101615137755},
  };
  std::vector<float> expected = {1.0, 2.0, 3.0, 4.0,  5.0,  6.0,
                                 7.0, 8.0, 9.0, 10.0, 11.0, 12.0};
  size_t shape[] = {3, 2, 2};
  size_t input_shape[] = {shape[0] / 2 + 1, shape[1], shape[2]};
  std::vector<float> result(shape[0] * shape[1] * shape[2], 0);
  auto handler0 = R2cFftHandlerF32::new_(shape[0]);
  ASSERT_THAT(
      ToStatus(ifft_r2c_f32(shape, ToConstSpan<ComplexF32>(input), input_shape,
                            1, ToSpan<RealF32>(result), shape, 1, handler0, 0)),
      IsOk());
  ASSERT_THAT(result, Pointwise(FloatNear(kTolerance), expected));
}

TEST(NdRustFftWrapperAdvancedTest, dct1_advanced_subarray_f64) {
  std::vector<double> input = {1.0, 2.0, 0.0, 3.0, 4.0, 0.0};
  std::vector<double> expected = {4.0, 6.0, -2.0, -2.0};
  std::vector<double> output(4, 0.0);

  auto handler = DctHandlerF64::new_(2);

  std::vector<size_t> shape = {2, 2};
  std::vector<size_t> inembed = {2, 3};
  std::vector<size_t> onembed = {2, 2};

  ASSERT_THAT(
      ToStatus(dct1_f64(shape, ToConstSpan<RealF64>(input), inembed, 1,
                        ToSpan<RealF64>(output), onembed, 1, handler, 0)),
      IsOk());
  ASSERT_THAT(output, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperAdvancedTest, dct1_advanced_stride_f64) {
  std::vector<double> input = {1.0, 0.0, 2.0, 0.0, 3.0, 0.0, 4.0, 0.0};
  std::vector<double> expected = {4.0, 6.0, -2.0, -2.0};
  std::vector<double> output(4, 0.0);

  auto handler = DctHandlerF64::new_(2);

  std::vector<size_t> shape = {2, 2};
  std::vector<size_t> inembed = {2, 2};
  std::vector<size_t> onembed = {2, 2};

  ASSERT_THAT(
      ToStatus(dct1_f64(shape, ToConstSpan<RealF64>(input), inembed, 2,
                        ToSpan<RealF64>(output), onembed, 1, handler, 0)),
      IsOk());
  ASSERT_THAT(output, Pointwise(DoubleNear(kTolerance), expected));
}

TEST(NdRustFftWrapperAdvancedTest, dct1_advanced_output_stride_and_embed_f64) {
  std::vector<double> input = {1.0, 2.0, 3.0, 4.0};
  std::vector<double> output(12, -42.0);

  auto handler = DctHandlerF64::new_(2);

  std::vector<size_t> shape = {2, 2};
  std::vector<size_t> inembed = {2, 2};
  std::vector<size_t> onembed = {2, 3};

  // The output buffer represents a 2x3 matrix with element stride 2.
  // The transform writes a 2x2 result into it.
  // Expected physical layout in the buffer:
  // [ 4.0, -42.0,  6.0, -42.0, -42.0, -42.0,
  //  -2.0, -42.0, -2.0, -42.0, -42.0, -42.0]
  ASSERT_THAT(
      ToStatus(dct1_f64(shape, ToConstSpan<RealF64>(input), inembed, 1,
                        ToSpan<RealF64>(output), onembed, 2, handler, 0)),
      IsOk());

  EXPECT_NEAR(output[0], 4.0, kTolerance);
  EXPECT_NEAR(output[2], 6.0, kTolerance);
  EXPECT_NEAR(output[6], -2.0, kTolerance);
  EXPECT_NEAR(output[8], -2.0, kTolerance);
  // Check that positions outside the transform output are unchanged.
  EXPECT_EQ(output[1], -42.0);
  EXPECT_EQ(output[3], -42.0);
  EXPECT_EQ(output[4], -42.0);
  EXPECT_EQ(output[5], -42.0);
  EXPECT_EQ(output[7], -42.0);
  EXPECT_EQ(output[9], -42.0);
  EXPECT_EQ(output[10], -42.0);
  EXPECT_EQ(output[11], -42.0);
}

}  // namespace
}  // namespace rust
