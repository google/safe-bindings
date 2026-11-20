#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "benchmark/benchmark.h"  // IWYU pragma: keep
#include "absl/types/span.h"
#include "crubit/roaring_bridge.h"

namespace roaring_bridge {
namespace {

constexpr uint32_t kNumContainers = 4;

// Builds a multi-container bitmap of Array containers (`count_per_container`
// elements per 2^16 block).
RoaringBitmap32 MakeArrayBitmap(uint32_t count_per_container, uint32_t step,
                                uint32_t phase) {
  RoaringBitmap32 bm;
  for (uint32_t key = 0; key < kNumContainers; ++key) {
    const uint32_t base = key << 16;
    for (uint32_t i = 0; i < count_per_container; ++i) {
      bm.Insert(base + ((phase + i * step) & 0xFFFF));
    }
  }
  return bm;
}

// Builds a multi-container bitmap of Bitmap (bitset) containers.
RoaringBitmap32 MakeBitsetBitmap(uint32_t step, uint32_t phase) {
  RoaringBitmap32 bm;
  for (uint32_t key = 0; key < kNumContainers; ++key) {
    const uint32_t base = key << 16;
    for (uint32_t low = phase; low < 65536; low += step) {
      bm.Insert(base + low);
    }
  }
  bm.RemoveRunCompression();
  return bm;
}

// Builds a multi-container bitmap of Run containers with `runs_per_container`
// disjoint runs per 2^16 block.
RoaringBitmap32 MakeRunBitmap(uint32_t runs_per_container, uint32_t run_len,
                              uint32_t phase) {
  RoaringBitmap32 bm;
  const uint32_t stride = 65536 / runs_per_container;
  for (uint32_t key = 0; key < kNumContainers; ++key) {
    const uint32_t base = key << 16;
    for (uint32_t r = 0; r < runs_per_container; ++r) {
      const uint32_t start = r * stride + phase;
      const uint32_t end = start + run_len < 65536 ? start + run_len : 65536;
      if (start < end) {
        bm.InsertRange(base + start, base + end);
      }
    }
  }
  bm.Optimize();
  return bm;
}

RoaringBitmap32 MakeBitmapForKind(int64_t kind) {
  switch (kind) {
    case 0:  // Array (~2000 elements/container)
      return MakeArrayBitmap(/*count_per_container=*/2000, /*step=*/31,
                             /*phase=*/0);
    case 1:  // Bitmap (~16384 elements/container)
      return MakeBitsetBitmap(/*step=*/4, /*phase=*/0);
    default:  // Run (64 runs of length 500/container)
      return MakeRunBitmap(/*runs_per_container=*/64, /*run_len=*/500,
                           /*phase=*/0);
  }
}

void BM_ReadMany(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  const size_t batch_size = static_cast<size_t>(state.range(1));
  std::vector<uint32_t> buffer(batch_size);
  uint64_t total_values = 0;
  for (auto _ : state) {
    RoaringBitmap32Cursor cursor;
    while (true) {
      const size_t count = bm.ReadMany(cursor, absl::MakeSpan(buffer));
      if (count == 0) {
        break;
      }
      total_values += count;
      benchmark::DoNotOptimize(buffer[0]);
    }
  }
  benchmark::DoNotOptimize(total_values);
  state.SetItemsProcessed(static_cast<int64_t>(total_values));
}

void BM_CopyValuesFrom(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  std::array<uint32_t, 64> buffer{};
  uint64_t total_values = 0;
  for (auto _ : state) {
    uint32_t start = 0;
    while (true) {
      const size_t count = bm.CopyValuesFrom(start, absl::MakeSpan(buffer));
      total_values += count;
      if (count < buffer.size() || buffer[count - 1] == UINT32_MAX) {
        break;
      }
      start = buffer[count - 1] + 1;
    }
  }
  benchmark::DoNotOptimize(total_values);
  state.SetItemsProcessed(static_cast<int64_t>(total_values));
}

void BM_CopyRunsFrom(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  std::array<uint32_t, 65> mins{};
  std::array<uint32_t, 65> maxes{};
  uint64_t total_runs = 0;
  for (auto _ : state) {
    uint32_t start = 0;
    while (true) {
      const size_t count =
          bm.CopyRunsFrom(start, absl::MakeSpan(mins), absl::MakeSpan(maxes));
      total_runs += count;
      if (count < mins.size() || maxes[count - 1] == UINT32_MAX) {
        break;
      }
      start = maxes[count - 1] + 1;
    }
  }
  benchmark::DoNotOptimize(total_runs);
  state.SetItemsProcessed(static_cast<int64_t>(total_runs));
}

void BM_FirstAtOrAfter(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  constexpr uint32_t kNumProbes = 256;
  std::array<uint32_t, kNumProbes> probes{};
  for (uint32_t i = 0; i < kNumProbes; ++i) {
    probes[i] = (i * 1021) % (kNumContainers << 16);
  }
  uint64_t sum = 0;
  for (auto _ : state) {
    for (const uint32_t probe : probes) {
      if (std::optional<uint32_t> hit = bm.FirstAtOrAfter(probe);
          hit.has_value()) {
        sum += *hit;
      }
    }
  }
  benchmark::DoNotOptimize(sum);
  state.SetItemsProcessed(state.iterations() * kNumProbes);
}

void BM_AddOffset(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  const int64_t offset = state.range(1);
  for (auto _ : state) {
    RoaringBitmap32 shifted = bm.AddOffset(offset);
    benchmark::DoNotOptimize(shifted);
  }
  state.SetItemsProcessed(state.iterations() * static_cast<int64_t>(bm.len()));
}

void BM_BitAnd_ArrayArray(benchmark::State& state) {
  const RoaringBitmap32 a =
      MakeArrayBitmap(/*count_per_container=*/2000, /*step=*/29, /*phase=*/0);
  const RoaringBitmap32 b =
      MakeArrayBitmap(/*count_per_container=*/2000, /*step=*/31, /*phase=*/0);
  for (auto _ : state) {
    RoaringBitmap32 out = a & b;
    benchmark::DoNotOptimize(out);
  }
}

void BM_BitAnd_BitmapBitmap(benchmark::State& state) {
  const RoaringBitmap32 a = MakeBitsetBitmap(/*step=*/3, /*phase=*/0);
  const RoaringBitmap32 b = MakeBitsetBitmap(/*step=*/5, /*phase=*/0);
  for (auto _ : state) {
    RoaringBitmap32 out = a & b;
    benchmark::DoNotOptimize(out);
  }
}

void BM_BitAnd_BitmapArray(benchmark::State& state) {
  const RoaringBitmap32 a = MakeBitsetBitmap(/*step=*/3, /*phase=*/0);
  const RoaringBitmap32 b =
      MakeArrayBitmap(/*count_per_container=*/2000, /*step=*/31, /*phase=*/0);
  for (auto _ : state) {
    RoaringBitmap32 out = a & b;
    benchmark::DoNotOptimize(out);
  }
}

void BM_BitAnd_BitmapRun(benchmark::State& state) {
  const RoaringBitmap32 a = MakeBitsetBitmap(/*step=*/3, /*phase=*/0);
  const RoaringBitmap32 b =
      MakeRunBitmap(/*runs_per_container=*/64, /*run_len=*/500, /*phase=*/100);
  for (auto _ : state) {
    RoaringBitmap32 out = a & b;
    benchmark::DoNotOptimize(out);
  }
}

void BM_BitAnd_RunRun(benchmark::State& state) {
  const RoaringBitmap32 a =
      MakeRunBitmap(/*runs_per_container=*/64, /*run_len=*/500, /*phase=*/0);
  const RoaringBitmap32 b = MakeRunBitmap(/*runs_per_container=*/1,
                                          /*run_len=*/40000, /*phase=*/5000);
  for (auto _ : state) {
    RoaringBitmap32 out = a & b;
    benchmark::DoNotOptimize(out);
  }
}

void BM_BitAndAssign_BitmapBitmap(benchmark::State& state) {
  const RoaringBitmap32 a = MakeBitsetBitmap(/*step=*/3, /*phase=*/0);
  const RoaringBitmap32 b = MakeBitsetBitmap(/*step=*/5, /*phase=*/0);
  for (auto _ : state) {
    RoaringBitmap32 copy(a);
    copy &= b;
    benchmark::DoNotOptimize(copy);
  }
}

void BM_RemoveRange(benchmark::State& state) {
  const RoaringBitmap32 bm = MakeBitmapForKind(state.range(0));
  for (auto _ : state) {
    RoaringBitmap32 copy(bm);
    const uint64_t removed = copy.RemoveRange(10000, (uint32_t{3} << 16) + 500);
    benchmark::DoNotOptimize(removed);
    benchmark::DoNotOptimize(copy);
  }
}

// Kind: 0 = Array, 1 = Bitmap, 2 = Run.
BENCHMARK(BM_ReadMany)
    ->Args({0, 64})
    ->Args({0, 256})
    ->Args({1, 64})
    ->Args({1, 256})
    ->Args({2, 64})
    ->Args({2, 256})
    ->MinTime(0.05);

BENCHMARK(BM_CopyValuesFrom)->Arg(0)->Arg(1)->Arg(2)->MinTime(0.05);
BENCHMARK(BM_CopyRunsFrom)->Arg(0)->Arg(1)->Arg(2)->MinTime(0.05);
BENCHMARK(BM_FirstAtOrAfter)->Arg(0)->Arg(1)->Arg(2)->MinTime(0.05);

BENCHMARK(BM_AddOffset)
    ->Args({0, 1000})
    ->Args({0, -1000})
    ->Args({1, 1000})
    ->Args({1, -1000})
    ->Args({2, 1000})
    ->Args({2, -1000})
    ->MinTime(0.05);

BENCHMARK(BM_BitAnd_ArrayArray)->MinTime(0.05);
BENCHMARK(BM_BitAnd_BitmapBitmap)->MinTime(0.05);
BENCHMARK(BM_BitAnd_BitmapArray)->MinTime(0.05);
BENCHMARK(BM_BitAnd_BitmapRun)->MinTime(0.05);
BENCHMARK(BM_BitAnd_RunRun)->MinTime(0.05);
BENCHMARK(BM_BitAndAssign_BitmapBitmap)->MinTime(0.05);
BENCHMARK(BM_RemoveRange)->Arg(0)->Arg(1)->Arg(2)->MinTime(0.05);

}  // namespace
}  // namespace roaring_bridge

BENCHMARK_MAIN();
