#include <fast_isqrt/fast_isqrt.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <random>
#include <string_view>
#include <type_traits>
#include <vector>

#if defined(__x86_64__) || defined(__amd64__)
#include <x86intrin.h>
#endif

using namespace fast_isqrt;

namespace {

constexpr std::size_t SPEED_SAMPLES = 32768;       // 入力データごとの要素数
constexpr uint64_t SPEED_REPEATS = 4096;           // 1試行あたりの走査回数
constexpr std::size_t SPEED_TRIALS = 5;             // 測定試行数
constexpr unsigned WARMUP_REPEATS = 8;              // ウォームアップの走査回数

// 計測結果が最適化で取り除かれないよう、計測後に値を保存する
volatile uint64_t benchmark_sink = 0;

// x86では計測区間の前後を命令フェンスで区切る
static inline uint64_t get_cpu_cycles_start() noexcept {
#if defined(__x86_64__) || defined(__amd64__)
    _mm_lfence();
    const uint64_t value = static_cast<uint64_t>(__rdtsc());
    _mm_lfence();
    return value;
#elif defined(__aarch64__)
    uint64_t value;
    asm volatile("isb\n\tmrs %0, cntvct_el0\n\tisb"
                 : "=r"(value) :: "memory");
    return value;
#else
#error "このベンチマークはx86-64またはAArch64が必要です。"
#endif
}

static inline uint64_t get_cpu_cycles_end() noexcept {
#if defined(__x86_64__) || defined(__amd64__)
    unsigned int aux;
    const uint64_t value = static_cast<uint64_t>(__rdtscp(&aux));
    _mm_lfence();
    return value;
#elif defined(__aarch64__)
    uint64_t value;
    asm volatile("isb\n\tmrs %0, cntvct_el0\n\tisb"
                 : "=r"(value) :: "memory");
    return value;
#endif
}

template <std::size_t Mod, unsigned Power>
struct ModNonPowers {
    static_assert(Mod <= UINT8_MAX + 1);

    struct Data {
        std::array<uint8_t, Mod> values{};
        std::size_t count = 0;

        constexpr std::size_t size() const noexcept { return count; }
        constexpr uint8_t operator[](std::size_t i) const noexcept {
            return values[i];
        }
    };

    static constexpr Data data = [] {
        Data result{};
        std::array<bool, Mod> is_power{};

        for (std::size_t x = 0; x < Mod; ++x) {
            std::size_t value = 1;
            for (unsigned k = 0; k < Power; ++k) {
                value = (value * x) % Mod;
            }
            is_power[value] = true;
        }

        for (std::size_t r = 0; r < Mod; ++r) {
            if (!is_power[r]) {
                result.values[result.count++] = static_cast<uint8_t>(r);
            }
        }

        return result;
    }();
};

constexpr auto NON_SQUARE_MOD64 = ModNonPowers<64, 2>::data;
constexpr auto NON_QUAD_MOD64 = ModNonPowers<64, 4>::data;
constexpr uint64_t QUAD_MOD64_MASK = generate_quad_mod_mask<64>();
constexpr uint64_t QUAD_MOD45_MASK = generate_quad_mod_mask<45>();

struct BenchmarkData {
    std::vector<uint64_t> random64;
    std::vector<uint64_t> squares64;
    std::vector<uint64_t> non_squares64;
    std::vector<uint64_t> fourth_powers64;
    std::vector<uint64_t> non_fourth_powers64;

    std::vector<uint128_t> random128;
    std::vector<uint128_t> squares128;
    std::vector<uint128_t> non_squares128;
    std::vector<uint128_t> fourth_powers128;
    std::vector<uint128_t> non_fourth_powers128;
    std::vector<uint128_t> mod64_reject128;
    std::vector<uint128_t> mod64_pass_mod45_reject128;
    std::vector<uint128_t> mod64_mod45_pass128;
};

// 最上位bitが立った128-bit整数を生成する
static inline uint128_t make_random128(std::mt19937_64& rng) noexcept {
    uint64_t hi = rng() | (uint64_t{1} << 63);
    if (hi == UINT64_MAX) --hi;
    return (static_cast<uint128_t>(hi) << 64) | rng();
}

// 指定したMod条件を満たす128-bit整数を生成する
static std::vector<uint128_t> make_filtered128(
    std::mt19937_64& rng,
    bool require_mod64,
    bool require_mod45
) {
    std::vector<uint128_t> data;
    data.reserve(SPEED_SAMPLES);

    const uint64_t max_attempts = static_cast<uint64_t>(SPEED_SAMPLES) * 10000;
    uint64_t attempts = 0;

    while (data.size() < SPEED_SAMPLES) {
        if (++attempts > max_attempts) {
            std::cerr << "合同条件を満たす入力を生成できませんでした。" << std::endl;
            std::exit(EXIT_FAILURE);
        }

        const uint128_t n = make_random128(rng);
        const unsigned r64 = static_cast<unsigned>(n & 63);
        const bool pass64 = ((QUAD_MOD64_MASK >> r64) & 1ULL) != 0;

        if (pass64 != require_mod64) continue;

        if (require_mod64) {
            const unsigned r45 = static_cast<unsigned>(n % 45);
            const bool pass45 = ((QUAD_MOD45_MASK >> r45) & 1ULL) != 0;
            if (pass45 != require_mod45) continue;
        }

        data.push_back(n);
    }

    return data;
}

// 全ベンチマークで使う入力データを一度だけ生成する
static BenchmarkData make_benchmark_data() {
    std::mt19937_64 rng(13337);
    BenchmarkData data;

    data.random64.resize(SPEED_SAMPLES);
    data.squares64.resize(SPEED_SAMPLES);
    data.non_squares64.resize(SPEED_SAMPLES);
    data.fourth_powers64.resize(SPEED_SAMPLES);
    data.non_fourth_powers64.resize(SPEED_SAMPLES);

    data.random128.resize(SPEED_SAMPLES);
    data.squares128.resize(SPEED_SAMPLES);
    data.non_squares128.resize(SPEED_SAMPLES);
    data.fourth_powers128.resize(SPEED_SAMPLES);
    data.non_fourth_powers128.resize(SPEED_SAMPLES);

    for (std::size_t i = 0; i < SPEED_SAMPLES; ++i) {
        // 64-bit入力
        data.random64[i] = rng();

        const uint64_t root64 = rng() & UINT32_MAX;
        data.squares64[i] = root64 * root64;

        const uint8_t non_square = NON_SQUARE_MOD64[rng() % NON_SQUARE_MOD64.size()];
        data.non_squares64[i] = (rng() & ~uint64_t{63}) | non_square;

        const uint64_t fourth_root64 = rng() & UINT16_MAX;
        const uint64_t square64 = fourth_root64 * fourth_root64;
        data.fourth_powers64[i] = square64 * square64;

        const uint8_t non_quad64 = NON_QUAD_MOD64[rng() % NON_QUAD_MOD64.size()];
        data.non_fourth_powers64[i] = (rng() & ~uint64_t{63}) | non_quad64;

        // 128-bit入力
        data.random128[i] = make_random128(rng);

        const uint64_t root128 = rng();
        data.squares128[i] = static_cast<uint128_t>(root128) * root128;

        const uint8_t non_square128 = NON_SQUARE_MOD64[rng() % NON_SQUARE_MOD64.size()];
        const uint64_t lo_square = (rng() & ~uint64_t{63}) | non_square128;
        data.non_squares128[i] = (static_cast<uint128_t>(rng()) << 64) | lo_square;

        const uint64_t fourth_root128 = (rng() & UINT32_MAX) | (uint64_t{1} << 31);
        const uint64_t square128 = fourth_root128 * fourth_root128;
        data.fourth_powers128[i] = static_cast<uint128_t>(square128) * square128;

        const uint8_t non_quad128 = NON_QUAD_MOD64[rng() % NON_QUAD_MOD64.size()];
        const uint64_t lo_quad = (rng() & ~uint64_t{63}) | non_quad128;
        data.non_fourth_powers128[i] = (static_cast<uint128_t>(rng()) << 64) | lo_quad;
    }

    // 128-bit 4乗数判定の入力分布別テスト
    data.mod64_reject128 = make_filtered128(rng, false, false);
    data.mod64_pass_mod45_reject128 = make_filtered128(rng, true, false);
    data.mod64_mod45_pass128 = make_filtered128(rng, true, true);

    return data;
}

struct Measurement {
    double ticks_per_call;
    uint64_t result_sum;
};

// 関数をコンパイル時に指定して計測する
// 戻り値の合計を保存し、計測対象の処理が除去されないようにする
// bool関数ではtrueの件数、それ以外の関数では結果のチェックサムになる
template <auto Function, class T>
static Measurement measure(const std::vector<T>& data) {
    uint64_t warm_sum = 0;

    for (unsigned rep = 0; rep < WARMUP_REPEATS; ++rep) {
        for (T n : data) {
            warm_sum += static_cast<uint64_t>(Function(n));
        }
    }

    benchmark_sink = warm_sum;

    uint64_t result_sum = 0;
    const uint64_t begin = get_cpu_cycles_start();

    for (uint64_t rep = 0; rep < SPEED_REPEATS; ++rep) {
        for (T n : data) {
            result_sum += static_cast<uint64_t>(Function(n));
        }
    }

    const uint64_t end = get_cpu_cycles_end();
    benchmark_sink = result_sum;

    const uint64_t calls = static_cast<uint64_t>(data.size()) * SPEED_REPEATS;

    return {
        static_cast<double>(end - begin) / calls,
        result_sum
    };
}

// 5試行の中央値を求める
static double median(std::array<double, SPEED_TRIALS> values) {
    std::sort(values.begin(), values.end());
    return values[SPEED_TRIALS / 2];
}

// 単一関数のベンチマークを行う
// 戻り値がboolの場合はtrueの件数も表示する
template <auto Function, class T>
static void benchmark_case(
    std::string_view name,
    const std::vector<T>& data
) {
    constexpr bool is_predicate = std::is_same_v<decltype(Function(T{})), bool>;

    std::array<double, SPEED_TRIALS> times{};
    uint64_t result_sum = 0;

    for (std::size_t trial = 0; trial < SPEED_TRIALS; ++trial) {
        const Measurement result = measure<Function>(data);
        times[trial] = result.ticks_per_call;
        result_sum = result.result_sum;
    }

    std::cout << "   " << std::left << std::setw(35) << name
              << std::right << std::setw(8) << median(times) << " ticks/call";

    if constexpr (is_predicate) {
        const uint64_t hits = result_sum / SPEED_REPEATS;
        std::cout << "  Hits: " << hits << "/" << data.size();
    }

    std::cout << std::endl;
}

// 2つの関数を同じ入力で比較する
// 計測前に全入力の判定結果が一致することを確認する
template <auto OldFunction, auto NewFunction>
static void benchmark_compare_case(
    std::string_view name,
    const std::vector<uint128_t>& data
) {
    for (uint128_t n : data) {
        if (OldFunction(n) != NewFunction(n)) {
            std::cerr << "判定結果が一致しません: " << name << std::endl;
            std::exit(EXIT_FAILURE);
        }
    }

    std::array<double, SPEED_TRIALS> old_times{};
    std::array<double, SPEED_TRIALS> new_times{};
    uint64_t old_hits = 0;
    uint64_t new_hits = 0;

    for (std::size_t trial = 0; trial < SPEED_TRIALS; ++trial) {
        Measurement old_result{};
        Measurement new_result{};

        // 測定順序を交互に変えて順序依存の偏りを抑える
        if ((trial & 1) == 0) {
            old_result = measure<OldFunction>(data);
            new_result = measure<NewFunction>(data);
        } else {
            new_result = measure<NewFunction>(data);
            old_result = measure<OldFunction>(data);
        }

        old_times[trial] = old_result.ticks_per_call;
        new_times[trial] = new_result.ticks_per_call;
        old_hits = old_result.result_sum / SPEED_REPEATS;
        new_hits = new_result.result_sum / SPEED_REPEATS;
    }

    const double old_median = median(old_times);
    const double new_median = median(new_times);

    std::cout << "   " << std::left << std::setw(28) << name
              << std::right
              << " old=" << std::setw(8) << old_median
              << " new=" << std::setw(8) << new_median
              << " speedup=" << std::setw(7)
              << old_median / new_median << "x"
              << "  Hits(old/new): " << old_hits << "/" << new_hits
              << std::endl;
}

static void print_section(std::string_view name) {
    std::cout << "\n [" << name << "]\n";
    std::cout << "--------------------------------------------------" << std::endl;
}

static void benchmark_isqrt64(const BenchmarkData& data) {
    print_section("isqrt64");
    benchmark_case<isqrt64>("Random 64-bit", data.random64);
}

static void benchmark_isqrt128(const BenchmarkData& data) {
    print_section("isqrt128");
    benchmark_case<isqrt128>("Random 128-bit", data.random128);
}

static void benchmark_perfect_square64(const BenchmarkData& data) {
    print_section("is_perfect_square64");
    benchmark_case<is_perfect_square64>("Random inputs", data.random64);
    benchmark_case<is_perfect_square64>("Perfect squares", data.squares64);
    benchmark_case<is_perfect_square64>("Non-squares (Mod64 reject)", data.non_squares64);
}

static void benchmark_perfect_square128(const BenchmarkData& data) {
    print_section("is_perfect_square128");
    benchmark_case<is_perfect_square128>("Random inputs", data.random128);
    benchmark_case<is_perfect_square128>("Perfect squares", data.squares128);
    benchmark_case<is_perfect_square128>("Non-squares (Mod64 reject)", data.non_squares128);
}

static void benchmark_perfect_fourth_power64(const BenchmarkData& data) {
    print_section("is_perfect_fourth_power64");
    benchmark_case<is_perfect_fourth_power64>("Random inputs", data.random64);
    benchmark_case<is_perfect_fourth_power64>("Perfect fourth powers", data.fourth_powers64);
    benchmark_case<is_perfect_fourth_power64>("Non-fourth powers (Mod64 reject)", data.non_fourth_powers64);
}

static void benchmark_perfect_fourth_power128(const BenchmarkData& data) {
    print_section("is_perfect_fourth_power128");
    
    benchmark_compare_case<
        is_perfect_fourth_power128,
        is_perfect_fourth_power128_unfiltered
    >("Random inputs", data.random128);
    
    benchmark_compare_case<
        is_perfect_fourth_power128,
        is_perfect_fourth_power128_unfiltered
    >("Mod64 reject", data.mod64_reject128);
    
    benchmark_compare_case<
        is_perfect_fourth_power128,
        is_perfect_fourth_power128_unfiltered
    >("Mod64 pass / Mod45 reject", data.mod64_pass_mod45_reject128);
    
    benchmark_compare_case<
        is_perfect_fourth_power128,
        is_perfect_fourth_power128_unfiltered
    >("Mod64 + Mod45 pass", data.mod64_mod45_pass128);
    
    benchmark_compare_case<
        is_perfect_fourth_power128,
        is_perfect_fourth_power128_unfiltered
    >("Perfect fourth powers", data.fourth_powers128);
}

} // 名前空間

int main() {
    std::cout << std::fixed << std::setprecision(3);
    std::cout << std::endl << "Performance & Latency Benchmark (TSC ticks)..." << std::endl;
    std::cout << "Samples=" << SPEED_SAMPLES
              << ", repeats=" << SPEED_REPEATS
              << ", trials=" << SPEED_TRIALS
              << ", warmup repeats=" << WARMUP_REPEATS << std::endl;
    std::cout << "Calls/trial="
              << static_cast<uint64_t>(SPEED_SAMPLES) * SPEED_REPEATS
              << ", calls/function="
              << static_cast<uint64_t>(SPEED_SAMPLES) * SPEED_REPEATS * SPEED_TRIALS
              << std::endl;

    const BenchmarkData data = make_benchmark_data();

    benchmark_isqrt64(data);
    benchmark_isqrt128(data);
    benchmark_perfect_square64(data);
    benchmark_perfect_square128(data);
    benchmark_perfect_fourth_power64(data);
    benchmark_perfect_fourth_power128(data);

    std::cout << std::endl << "[OK] Benchmark Completed Successfully!" << std::endl;
    return 0;
}
