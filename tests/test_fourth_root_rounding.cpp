#include <fast_isqrt/fast_isqrt.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cfenv>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#if defined(__x86_64__) || defined(__amd64__)
#include <x86intrin.h>
#endif

#if defined(__SSE4_1__) && (defined(__x86_64__) || defined(__amd64__))
#include <smmintrin.h>
#endif

using namespace fast_isqrt;

namespace {

constexpr std::size_t SAMPLE_COUNT = 8192*8;
constexpr uint64_t REPEATS = 1024;
constexpr std::size_t TRIALS = 5;

constexpr uint64_t QUAD_MOD64_MASK = generate_quad_mod_mask<64>();
constexpr uint64_t QUAD_MOD45_MASK = generate_quad_mod_mask<45>();

struct Sample {
    double x;
    uint64_t expected;
};

using Samples = std::vector<Sample>;

// 入力nに対して、現在の近似4乗根アルゴリズムが返すdoubleを計算する
static inline double approximate_fourth_root(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    const unsigned shift = 75u - static_cast<unsigned>(__builtin_clzll(hi));
    const unsigned q = shift >> 2;
    const unsigned t = shift & 3u;
    const uint64_t top = static_cast<uint64_t>(n >> shift);

    const double top_d = static_cast<double>(top);
    const uint64_t top_bits =
        std::bit_cast<uint64_t>(top_d) + (static_cast<uint64_t>(t) << 52);
    const double scaled_top = std::bit_cast<double>(top_bits);
    const double root_small = sqrt_d(sqrt_d(scaled_top));
    const uint64_t root_bits =
        std::bit_cast<uint64_t>(root_small) + (static_cast<uint64_t>(q) << 52);

    return std::bit_cast<double>(root_bits);
}

// 真の4乗数を生成し、近似値と正しい整数根を保存する
static Samples make_fourth_power_samples(std::mt19937_64& rng) {
    Samples samples;
    samples.reserve(SAMPLE_COUNT + 80);

    for (std::size_t i = 0; i < SAMPLE_COUNT; ++i) {
        const uint64_t r = 65536 + rng() % (UINT32_MAX - 65536ULL + 1);
        const uint64_t r2 = r * r;
        const uint128_t n = static_cast<uint128_t>(r2) * r2;
        samples.push_back({approximate_fourth_root(n), r});
    }

    // ビット長の境界と、その近傍の根も追加する
    for (unsigned bit = 16; bit <= 32; ++bit) {
        const uint64_t p = uint64_t{1} << bit;
        for (int delta : {-2, -1, 0, 1, 2}) {
            if (delta < 0 && p < static_cast<uint64_t>(-delta)) continue;
            const uint64_t r = static_cast<uint64_t>(static_cast<int64_t>(p) + delta);
            if (r < 65536 || r > UINT32_MAX) continue;

            const uint64_t r2 = r * r;
            const uint128_t n = static_cast<uint128_t>(r2) * r2;
            samples.push_back({approximate_fourth_root(n), r});
        }
    }

    return samples;
}

// Mod64とMod45の4乗剰余条件を両方通過する非4乗数を生成する
static Samples make_filtered_non_power_samples(std::mt19937_64& rng) {
    Samples samples;
    samples.reserve(SAMPLE_COUNT);

    while (samples.size() < SAMPLE_COUNT) {
        const uint128_t n = (static_cast<uint128_t>(rng()) << 64) | rng();
        const uint64_t hi = static_cast<uint64_t>(n >> 64);
        if (hi == 0 || hi == UINT64_MAX) continue;

        const unsigned r64 = static_cast<unsigned>(n & 63);
        if (((QUAD_MOD64_MASK >> r64) & 1ULL) == 0) continue;

        const unsigned r45 = static_cast<unsigned>(n % 45);
        if (((QUAD_MOD45_MASK >> r45) & 1ULL) == 0) continue;

        samples.push_back({approximate_fourth_root(n), 0});
    }

    return samples;
}

// 方式1：正の値を単純に整数へ変換する（floorと同じ。比較用）
[[nodiscard]] static inline uint64_t convert_floor(double x) noexcept {
    return static_cast<uint64_t>(x);
}

// 方式2：整数部分を取り、元の値が整数部分より大きければ1を足す
[[nodiscard]] static inline uint64_t convert_floor_compare(double x) noexcept {
    const uint64_t i = static_cast<uint64_t>(x);
    return i + static_cast<uint64_t>(x > static_cast<double>(i));
}

// 方式3：整数部分を取り、元の値と異なれば1を足す
[[nodiscard]] static inline uint64_t convert_floor_not_equal(double x) noexcept {
    const uint64_t i = static_cast<uint64_t>(x);
    return i + static_cast<uint64_t>(x != static_cast<double>(i));
}

// 方式4：0.5を足してから符号なし整数へ変換する
[[nodiscard]] static inline uint64_t convert_add_half_u64(double x) noexcept {
    return static_cast<uint64_t>(x + 0.5);
}

// 方式5：0.5を足してから符号付き整数へ変換し、符号なしに戻す
[[nodiscard]] static inline uint64_t convert_add_half_i64(double x) noexcept {
    return static_cast<uint64_t>(static_cast<int64_t>(x + 0.5));
}

// 方式6：誤差上界より大きい小さな定数を足してから切り捨てる
[[nodiscard]] static inline uint64_t convert_add_epsilon_19(double x) noexcept {
    return static_cast<uint64_t>(x + 0x1p-19);
}

// 方式7：さらに小さい補正量を加える
[[nodiscard]] static inline uint64_t convert_add_epsilon_20(double x) noexcept {
    return static_cast<uint64_t>(x + 0x1p-20);
}

// 方式8：さらに小さい補正量を加える（実験用）
[[nodiscard]] static inline uint64_t convert_add_epsilon_21(double x) noexcept {
    return static_cast<uint64_t>(x + 0x1p-21);
}

// 方式9：さらに小さい補正量を加える（実験用）
[[nodiscard]] static inline uint64_t convert_add_epsilon_22(double x) noexcept {
    return static_cast<uint64_t>(x + 0x1p-22);
}

// 方式10：std::ceilで切り上げる
[[nodiscard]] static inline uint64_t convert_std_ceil(double x) noexcept {
    return static_cast<uint64_t>(std::ceil(x));
}

// 方式11：std::floorで切り下げた後、端数があれば1を足す
[[nodiscard]] static inline uint64_t convert_std_floor_compare(double x) noexcept {
    const double f = std::floor(x);
    return static_cast<uint64_t>(f) + static_cast<uint64_t>(x > f);
}

// 方式12：std::roundで最近接整数に丸める
[[nodiscard]] static inline uint64_t convert_std_round(double x) noexcept {
    return static_cast<uint64_t>(std::round(x));
}

// 方式13：現在の丸めモードで整数に丸める（通常は最近接・偶数丸め）
[[nodiscard]] static inline uint64_t convert_nearbyint(double x) noexcept {
    return static_cast<uint64_t>(std::nearbyint(x));
}

// 方式14：現在の丸めモードで整数に丸める
[[nodiscard]] static inline uint64_t convert_rint(double x) noexcept {
    return static_cast<uint64_t>(std::rint(x));
}

// 方式15：llroundで最近接整数に丸める
[[nodiscard]] static inline uint64_t convert_llround(double x) noexcept {
    return static_cast<uint64_t>(std::llround(x));
}

// 方式16：modfで整数部分と小数部分を分離する
[[nodiscard]] static inline uint64_t convert_modf(double x) noexcept {
    double integral;
    const double fractional = std::modf(x, &integral);
    return static_cast<uint64_t>(integral) + static_cast<uint64_t>(fractional > 0.0);
}

// 方式17：直前のdoubleへ1つ戻し、そのfloorに1を足す
[[nodiscard]] static inline uint64_t convert_previous_double(double x) noexcept {
    const uint64_t bits = std::bit_cast<uint64_t>(x);
    const double previous = std::bit_cast<double>(bits - 1);
    return static_cast<uint64_t>(previous) + 1;
}

// 方式18：nextafterで直前のdoubleを求め、そのfloorに1を足す
[[nodiscard]] static inline uint64_t convert_nextafter(double x) noexcept {
    const double previous = std::nextafter(x, -std::numeric_limits<double>::infinity());
    return static_cast<uint64_t>(previous) + 1;
}

#if defined(__x86_64__) || defined(__amd64__)
// 方式19：CVTSD2SIで現在の丸めモードに従って整数化する
[[nodiscard]] static inline uint64_t convert_x86_cvt(double x) noexcept {
    int64_t result;
    __asm__("cvtsd2si %1, %0" : "=r"(result) : "x"(x));
    return static_cast<uint64_t>(result);
}

// 方式20：CVTTSD2SIで切り捨て、元の値と比較して必要なら1を足す
[[nodiscard]] static inline uint64_t convert_x86_cvtt_compare(double x) noexcept {
    int64_t result;
    __asm__("cvttsd2si %1, %0" : "=r"(result) : "x"(x));
    return static_cast<uint64_t>(result) +
           static_cast<uint64_t>(x > static_cast<double>(result));
}
#endif

#if defined(__SSE4_1__) && (defined(__x86_64__) || defined(__amd64__))
// 方式21：ROUNDPSDで最近接・偶数丸めし、CVTTSD2SIで整数化する
[[nodiscard]] static inline uint64_t convert_sse41_nearest(double x) noexcept {
    const __m128d value = _mm_set_sd(x);
    const __m128d rounded = _mm_round_sd(
        value, value, _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC
    );
    return static_cast<uint64_t>(_mm_cvttsd_si64(rounded));
}

// 方式22：ROUNDPSDで切り上げ、CVTTSD2SIで整数化する
[[nodiscard]] static inline uint64_t convert_sse41_ceil(double x) noexcept {
    const __m128d value = _mm_set_sd(x);
    const __m128d rounded = _mm_round_sd(
        value, value, _MM_FROUND_TO_POS_INF | _MM_FROUND_NO_EXC
    );
    return static_cast<uint64_t>(_mm_cvttsd_si64(rounded));
}
#endif

// TSCの開始値を取得する
[[nodiscard]] static inline uint64_t read_tsc_start() noexcept {
#if defined(__x86_64__) || defined(__amd64__)
    _mm_lfence();
    const uint64_t result = __rdtsc();
    _mm_lfence();
    return result;
#else
    return 0;
#endif
}

// TSCの終了値を取得する
[[nodiscard]] static inline uint64_t read_tsc_end() noexcept {
#if defined(__x86_64__) || defined(__amd64__)
    unsigned int aux;
    const uint64_t result = __rdtscp(&aux);
    _mm_lfence();
    return result;
#else
    return 0;
#endif
}

// 方式ごとの計測結果
struct Timing {
    double ticks_per_call;
    uint64_t checksum;
};

template<auto Convert>
static uint64_t count_errors(const Samples& samples) {
    uint64_t errors = 0;
    for (const Sample& sample : samples) {
        errors += static_cast<uint64_t>(Convert(sample.x) != sample.expected);
    }
    return errors;
}

template<auto Convert>
static Timing measure(const Samples& samples) {
    std::array<double, TRIALS> times{};
    uint64_t checksum = 0;
    const uint64_t calls = static_cast<uint64_t>(samples.size()) * REPEATS;

    // 事前にウォームアップする
    uint64_t warm = 0;
    for (unsigned repeat = 0; repeat < 4; ++repeat) {
        for (const Sample& sample : samples) {
            warm += Convert(sample.x);
        }
    }

    for (std::size_t trial = 0; trial < TRIALS; ++trial) {
        uint64_t sums[4]{};
        const uint64_t begin = read_tsc_start();

        for (uint64_t repeat = 0; repeat < REPEATS; ++repeat) {
            for (std::size_t i = 0; i < samples.size(); ++i) {
                sums[i & 3] += Convert(samples[i].x);
            }
        }

        const uint64_t end = read_tsc_end();
        times[trial] = static_cast<double>(end - begin) / calls;
        checksum = sums[0] + sums[1] + sums[2] + sums[3];
        checksum += warm;
    }

    std::sort(times.begin(), times.end());
    return {times[TRIALS / 2], checksum};
}

template<auto Convert>
static void benchmark_method(
    std::string_view name,
    const Samples& fourth_powers,
    const Samples& filtered_candidates
) {
    const uint64_t errors = count_errors<Convert>(fourth_powers);
    const Timing power_timing = measure<Convert>(fourth_powers);
    const Timing filtered_timing = measure<Convert>(filtered_candidates);

    std::cout << std::left << std::setw(29) << name
              << " 誤答=" << std::setw(8) << errors
              << " 真の4乗数=" << std::setw(8)
              << power_timing.ticks_per_call
              << " 通過候補=" << std::setw(8)
              << filtered_timing.ticks_per_call
              << " checksum(4乗数)=" << power_timing.checksum
              << " checksum(通過候補)=" << filtered_timing.checksum
              << std::endl;
}

} // 名前空間

int main() {
#if defined(_WIN32)
    // WindowsコンソールにUTF-8で出力する
    SetConsoleOutputCP(CP_UTF8);
#endif

#if !defined(__x86_64__) && !defined(__amd64__)
    std::cerr << "このテストはx86-64のTSCを使用します。" << std::endl;
    return 1;
#endif

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "4乗根近似値の整数化方式比較" << std::endl;
    std::cout << "Samples=" << SAMPLE_COUNT
              << ", repeats=" << REPEATS
              << ", trials=" << TRIALS << std::endl;
    std::cout << "単位: TSC ticks/call。誤答は真の4乗数に対する根の不一致数。"
              << std::endl << std::endl;

    if (std::fegetround() != FE_TONEAREST) {
        std::cerr << "注意: 現在の浮動小数点丸めモードが最近接・偶数丸めではありません。"
                  << std::endl;
    }

    std::mt19937_64 rng(0x4f1bbcdc12345678ULL);
    const Samples fourth_powers = make_fourth_power_samples(rng);
    const Samples filtered_candidates = make_filtered_non_power_samples(rng);

    std::cout << "真の4乗数サンプル: " << fourth_powers.size() << std::endl;
    std::cout << "Mod64・Mod45通過候補: " << filtered_candidates.size() << std::endl;
    std::cout << "------------------------------------------------------------" << std::endl;

    benchmark_method<convert_floor>("floor（単純変換）", fourth_powers, filtered_candidates);
    benchmark_method<convert_floor_compare>("floor + 比較（提案方式）", fourth_powers, filtered_candidates);
    benchmark_method<convert_floor_not_equal>("floor + 不一致比較", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_half_u64>("x + 0.5 → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_half_i64>("x + 0.5 → int64_t → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_epsilon_19>("x + 2^-19 → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_epsilon_20>("x + 2^-20 → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_epsilon_21>("x + 2^-21 → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_add_epsilon_22>("x + 2^-22 → uint64_t", fourth_powers, filtered_candidates);
    benchmark_method<convert_std_ceil>("std::ceil", fourth_powers, filtered_candidates);
    benchmark_method<convert_std_floor_compare>("std::floor + 比較", fourth_powers, filtered_candidates);
    benchmark_method<convert_std_round>("std::round", fourth_powers, filtered_candidates);
    benchmark_method<convert_nearbyint>("std::nearbyint", fourth_powers, filtered_candidates);
    benchmark_method<convert_rint>("std::rint", fourth_powers, filtered_candidates);
    benchmark_method<convert_llround>("std::llround", fourth_powers, filtered_candidates);
    benchmark_method<convert_modf>("std::modf + 比較", fourth_powers, filtered_candidates);
    benchmark_method<convert_previous_double>("bit操作で直前のdouble", fourth_powers, filtered_candidates);
    benchmark_method<convert_nextafter>("std::nextafter + floor", fourth_powers, filtered_candidates);

#if defined(__x86_64__) || defined(__amd64__)
    benchmark_method<convert_x86_cvt>("x86 CVTSD2SI", fourth_powers, filtered_candidates);
    benchmark_method<convert_x86_cvtt_compare>("x86 CVTTSD2SI + 比較", fourth_powers, filtered_candidates);
#endif

#if defined(__SSE4_1__) && (defined(__x86_64__) || defined(__amd64__))
    benchmark_method<convert_sse41_nearest>("SSE4.1 RN + CVTTSD2SI", fourth_powers, filtered_candidates);
    benchmark_method<convert_sse41_ceil>("SSE4.1 CEIL + CVTTSD2SI", fourth_powers, filtered_candidates);
#endif

    std::cout << "------------------------------------------------------------" << std::endl;
    std::cout << "[OK] 比較完了" << std::endl;
    return 0;
}
