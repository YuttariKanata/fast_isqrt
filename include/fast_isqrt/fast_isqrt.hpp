#ifndef FAST_ISQRT_HPP
#define FAST_ISQRT_HPP

#include <bit>
#include <cstdint>
#include <limits>

#ifndef __SIZEOF_INT128__
#error "fast_isqrt requires 128-bit integer support (__int128_t / __uint128_t) in Clang or GCC."
#endif

namespace fast_isqrt {

using uint128_t = unsigned __int128;

// double sqrt

[[nodiscard]] static inline uint64_t sqrt_u64(uint64_t n) noexcept {
    double x = static_cast<double>(n);
#if defined(__AVX__) && (defined(__x86_64__) || defined(__amd64__))
    __asm__("vsqrtsd %0, %0, %0" : "+x"(x));
#elif defined(__SSE2__) && (defined(__x86_64__) || defined(__amd64__))
    __asm__("sqrtsd %0, %0" : "+x"(x));
#else
    x = __builtin_sqrt(x);
#endif
    return static_cast<uint64_t>(x);
}

[[nodiscard]] static inline double sqrt_d(double x) noexcept {
#if defined(__AVX__) && (defined(__x86_64__) || defined(__amd64__))
    __asm__("vsqrtsd %0, %0, %0" : "+x"(x));
#elif defined(__SSE2__) && (defined(__x86_64__) || defined(__amd64__))
    __asm__("sqrtsd %0, %0" : "+x"(x));
#else
    x = __builtin_sqrt(x);
#endif
    return x;
}


//////////  64bit isqrt / with square / with remainder  //////////

[[gnu::noinline, gnu::cold]] static uint64_t
correct_isqrt64(uint64_t x) noexcept {
    return x - 1;
}

[[nodiscard]] inline uint64_t isqrt64(uint64_t n) noexcept {
    const uint64_t x = sqrt_u64(n);
    const uint64_t remainder = n - x * x;

    // Unsigned underflow marks an overshoot in the top bit.
    if (remainder >> 63) [[unlikely]] {
        return correct_isqrt64(x);
    }

    return x;
}

struct alignas(16) IsqrtSquare64 {
    uint64_t root;
    uint64_t sq;
};

[[gnu::noinline, gnu::cold]] static IsqrtSquare64
correct_isqrt64_with_square(uint64_t x, uint64_t sq) noexcept {
    sq -= (x << 1) - 1;
    return IsqrtSquare64{x - 1, sq};
}

[[nodiscard]] inline IsqrtSquare64 isqrt64_with_square(uint64_t n) noexcept {
    const uint64_t x = sqrt_u64(n);
    const uint64_t sq = x * x;

    if ((n - sq) >> 63) [[unlikely]] {
        return correct_isqrt64_with_square(x, sq);
    }

    return IsqrtSquare64{x, sq};
}

struct alignas(16) IsqrtRemainder64 {
    uint64_t root;
    uint64_t remainder;
};

[[gnu::noinline, gnu::cold]] static IsqrtRemainder64
correct_isqrt64_with_remainder(uint64_t x, uint64_t remainder) noexcept {
    remainder += (x << 1) - 1;
    return IsqrtRemainder64{x - 1, remainder};
}

[[nodiscard]] static inline IsqrtRemainder64
isqrt64_with_remainder(uint64_t n) noexcept {
    const uint64_t x = sqrt_u64(n);
    const uint64_t remainder = n - x * x;

    if (remainder >> 63) [[unlikely]] {
        return correct_isqrt64_with_remainder(x, remainder);
    }

    return IsqrtRemainder64{x, remainder};
}



//////////  128bit isqrt / with square / with remainder  //////////

[[gnu::noinline, gnu::cold]] static uint64_t
correct_isqrt128(uint128_t x, uint64_t hi) noexcept {
    if (hi == 0) {
        return isqrt64(static_cast<uint64_t>(x));
    }
    return UINT64_MAX;
}

[[nodiscard]] inline uint64_t isqrt128(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0 || hi == UINT64_MAX) [[unlikely]] {
        return correct_isqrt128(n, hi);
    }

    const int a = __builtin_clzll(hi) >> 1;

    //x86限定で無駄なassemblyを無理やり吐かないようにする
#if defined(__x86_64__) || defined(__amd64__)
    const unsigned shift = static_cast<unsigned>(a << 1);
    const uint64_t n_lo = static_cast<uint64_t>(n);
    uint64_t u = hi;
    __asm__("shldq %%cl, %1, %0"
        : "+r"(u)
        : "r"(n_lo), "c"(shift)
        : "cc");
    const uint64_t scaled_lo = n_lo << shift;
#else
    const uint128_t scaled_n = n << (a << 1);
    const uint64_t u = static_cast<uint64_t>(scaled_n >> 64);
    const uint64_t scaled_lo = static_cast<uint64_t>(scaled_n);
#endif

    const auto [isqu, remainder] = isqrt64_with_remainder(u);

    const uint64_t quotient =
        ((remainder << 31) | (scaled_lo >> 33)) / isqu;
    const uint64_t base = isqu << (32 - a);
    const uint64_t x = base + (quotient >> a);

    const uint128_t final_remainder =
        n - static_cast<uint128_t>(x) * x;
    return x - static_cast<uint64_t>(final_remainder >> 127);
}

struct alignas(16) IsqrtSquare128 {
    uint64_t root;
    uint128_t sq;
};

[[gnu::noinline, gnu::cold]] static IsqrtSquare128
correct_isqrt128_with_square(uint64_t x, uint128_t sq) noexcept {
    sq -= (static_cast<uint128_t>(x) << 1) - 1;
    return IsqrtSquare128{x - 1, sq};
}

[[gnu::noinline, gnu::cold]] static IsqrtSquare128
handle_max_isqrt128_with_square(uint128_t x, uint64_t hi) noexcept {
    if (hi == 0) {
        const auto [root, sq] = isqrt64_with_square(static_cast<uint64_t>(x));
        return IsqrtSquare128{root, static_cast<uint128_t>(sq)};
    }
    constexpr uint64_t root = UINT64_MAX;
    constexpr uint128_t sq = (static_cast<uint128_t>(UINT64_MAX) * UINT64_MAX);
    return IsqrtSquare128{root, sq};
}

[[nodiscard]] inline IsqrtSquare128 isqrt128_with_square(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0 || hi == UINT64_MAX) [[unlikely]] {
        return handle_max_isqrt128_with_square(n, hi);
    }

    const int a = __builtin_clzll(hi) >> 1;

    //x86限定で無駄なassemblyを無理やり吐かないようにする
#if defined(__x86_64__) || defined(__amd64__)
    const unsigned shift = static_cast<unsigned>(a << 1);
    const uint64_t n_lo = static_cast<uint64_t>(n);
    uint64_t u = hi;
    __asm__("shldq %%cl, %1, %0"
        : "+r"(u)
        : "r"(n_lo), "c"(shift)
        : "cc");
    const uint64_t scaled_lo = n_lo << shift;
#else
    const uint128_t scaled_n = n << (a << 1);
    const uint64_t u = static_cast<uint64_t>(scaled_n >> 64);
    const uint64_t scaled_lo = static_cast<uint64_t>(scaled_n);
#endif

    const auto [isqu, remainder] = isqrt64_with_remainder(u);

    const uint64_t quotient =
        ((remainder << 31) | (scaled_lo >> 33)) /
        isqu;
    const uint64_t base = isqu << (32 - a);
    const uint64_t x = base + (quotient >> a);

    const uint128_t sq = static_cast<uint128_t>(x) * x;
    const uint128_t final_remainder = n - sq;

    if (final_remainder >> 127) [[unlikely]] {
        return correct_isqrt128_with_square(x, sq);
    }

    return IsqrtSquare128{x, sq};
}

struct alignas(16) IsqrtRemainder128 {
    uint64_t root;
    uint128_t remainder;
};

[[gnu::noinline, gnu::cold]] static IsqrtRemainder128
correct_isqrt128_with_remainder(uint64_t x, uint128_t remainder) noexcept {
    remainder += (static_cast<uint128_t>(x) << 1) - 1;
    return IsqrtRemainder128{x - 1, remainder};
}

[[gnu::noinline, gnu::cold]] static IsqrtRemainder128
handle_max_isqrt128_with_remainder(uint128_t n, uint64_t hi) noexcept {
    if (hi == 0) {
        const auto [root, rem] = isqrt64_with_remainder(static_cast<uint64_t>(n));
        return IsqrtRemainder128{root, static_cast<uint128_t>(rem)};
    }
    constexpr uint64_t root = UINT64_MAX;
    constexpr uint128_t max_sq = (static_cast<uint128_t>(UINT64_MAX) * UINT64_MAX);
    return IsqrtRemainder128{root, n - max_sq};
}

[[nodiscard]] inline IsqrtRemainder128 isqrt128_with_remainder(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0 || hi == UINT64_MAX) [[unlikely]] {
        return handle_max_isqrt128_with_remainder(n, hi);
    }

    const int a = __builtin_clzll(hi) >> 1;

    //x86限定で無駄なassemblyを無理やり吐かないようにする
#if defined(__x86_64__) || defined(__amd64__)
    const unsigned shift = static_cast<unsigned>(a << 1);
    const uint64_t n_lo = static_cast<uint64_t>(n);
    uint64_t u = hi;
    __asm__("shldq %%cl, %1, %0"
        : "+r"(u)
        : "r"(n_lo), "c"(shift)
        : "cc");
    const uint64_t scaled_lo = n_lo << shift;
#else
    const uint128_t scaled_n = n << (a << 1);
    const uint64_t u = static_cast<uint64_t>(scaled_n >> 64);
    const uint64_t scaled_lo = static_cast<uint64_t>(scaled_n);
#endif

    const auto [isqu, remainder] = isqrt64_with_remainder(u);

    const uint64_t quotient =
        ((remainder << 31) | (scaled_lo >> 33)) /
        isqu;
    const uint64_t base = isqu << (32 - a);
    const uint64_t x = base + (quotient >> a);

    const uint128_t sq = static_cast<uint128_t>(x) * x;
    const uint128_t final_remainder = n - sq;

    if (final_remainder >> 127) [[unlikely]] {
        return correct_isqrt128_with_remainder(x, final_remainder);
    }

    return IsqrtRemainder128{x, final_remainder};
}



//////////  is_perfect_square  //////////

template <uint64_t Mod>
[[nodiscard]] constexpr uint64_t generate_sq_mod_mask() noexcept {
    static_assert(Mod <= 64, "Mod must be <= 64 for 64-bit mask");
    uint64_t mask = 0;
    for (uint64_t i = 0; i < Mod; ++i) {
        mask |= (1ULL << ((i * i) % Mod));
    }
    return mask;
}

// 64-bit 平方判定
[[nodiscard]] inline bool is_perfect_square64(uint64_t n) noexcept {
    constexpr uint64_t sq_mod64_mask = generate_sq_mod_mask<64>();
    if ((sq_mod64_mask & (1ULL << (n & 63))) == 0) [[likely]] {
        return false;
    }

    // constexpr uint64_t sq_mod63_mask = generate_sq_mod_mask<63>();
    // if ((sq_mod63_mask & (1ULL << (n % 63))) == 0) [[likely]] {
    //     return false;
    // }

    const uint64_t r = sqrt_u64(n);
    return r * r == n;
}

// 128-bit 平方判定

[[gnu::noinline, gnu::cold]] static bool
correct_is_perfect_square128(uint128_t x, uint64_t hi) noexcept {
    if (hi == 0) {
        return is_perfect_square64(static_cast<uint64_t>(x));
    }
    return static_cast<uint128_t>(UINT64_MAX) * UINT64_MAX == x;
}

[[nodiscard]] inline bool is_perfect_square128(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0 || hi == UINT64_MAX) [[unlikely]] {
        return correct_is_perfect_square128(n, hi);
    }

    constexpr uint64_t sq_mod64_mask = generate_sq_mod_mask<64>();
    if ((sq_mod64_mask & (1ULL << (n & 63))) == 0) [[likely]] {
        return false;
    }

    // constexpr uint64_t sq_mod63_mask = generate_sq_mod_mask<63>();
    // if ((sq_mod63_mask & (1ULL << (n % 63))) == 0) [[likely]] {
    //     return false;
    // }

    // 128-bit での最終検証
    const int a = __builtin_clzll(hi) >> 1;

    //x86限定で無駄なassemblyを無理やり吐かないようにする
#if defined(__x86_64__) || defined(__amd64__)
    const unsigned shift = static_cast<unsigned>(a << 1);
    const uint64_t n_lo = static_cast<uint64_t>(n);
    uint64_t u = hi;
    __asm__("shldq %%cl, %1, %0"
        : "+r"(u)
        : "r"(n_lo), "c"(shift)
        : "cc");
    const uint64_t scaled_lo = n_lo << shift;
#else
    const uint128_t scaled_n = n << (a << 1);
    const uint64_t u = static_cast<uint64_t>(scaled_n >> 64);
    const uint64_t scaled_lo = static_cast<uint64_t>(scaled_n);
#endif

    const auto [isqu, remainder] = isqrt64_with_remainder(u);

    const uint64_t quotient =
        ((remainder << 31) | (scaled_lo >> 33)) / isqu;
    const uint64_t base = isqu << (32 - a);
    const uint64_t x = base + (quotient >> a);

    return static_cast<uint128_t>(x) * x == n;
}



//////////  is_perfect_fourth_power  //////////

template <uint64_t Mod>
[[nodiscard]] constexpr uint64_t generate_quad_mod_mask() noexcept {
    static_assert(Mod <= 64, "Mod must be <= 64 for 64-bit mask");
    uint64_t mask = 0;
    for (uint64_t i = 0; i < Mod; ++i) {
        const uint64_t i2 = i*i;
        mask |= (1ULL << ((i2 * i2) % Mod));
    }
    return mask;
}

[[nodiscard]] inline bool is_perfect_fourth_power64(uint64_t n) noexcept {
    constexpr uint64_t quad_mod64_mask = generate_quad_mod_mask<64>();
    if ((quad_mod64_mask & (1ULL << (n & 63))) == 0) [[likely]] {
        return false;
    }

    // constexpr uint64_t quad_mod63_mask = generate_quad_mod_mask<45>();
    // if ((quad_mod63_mask & (1ULL << (n % 45))) == 0) [[likely]] {
    //     return false;
    // }

    const uint64_t r = sqrt_u64(n);
    if (r * r != n) [[likely]] {
        return false;
    }

    return is_perfect_square64(r);
}

[[gnu::noinline, gnu::cold]] static bool
correct_is_perfect_fourth_power128(uint128_t x, uint64_t hi) noexcept {
    if (hi == 0) {
        return is_perfect_fourth_power64(static_cast<uint64_t>(x));
    }
    return false;
}

[[nodiscard]] inline bool is_perfect_fourth_power128(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0 || hi == UINT64_MAX) [[unlikely]] {
        return correct_is_perfect_fourth_power128(n, hi);
    }

    constexpr uint64_t quad_mod64_mask = generate_quad_mod_mask<64>();
    if ((quad_mod64_mask & (1ULL << (n & 63))) == 0) [[likely]] {
        return false;
    }

    constexpr uint64_t quad_mod45_mask = generate_quad_mod_mask<45>();
    if ((quad_mod45_mask & (1ULL << (n % 45))) == 0) [[likely]] {
        return false;
    }

    // 128-bit での最終検証
    const int a = __builtin_clzll(hi) >> 1;

    //x86限定で無駄なassemblyを無理やり吐かないようにする
#if defined(__x86_64__) || defined(__amd64__)
    const unsigned shift = static_cast<unsigned>(a << 1);
    const uint64_t n_lo = static_cast<uint64_t>(n);
    uint64_t u = hi;
    __asm__("shldq %%cl, %1, %0"
        : "+r"(u)
        : "r"(n_lo), "c"(shift)
        : "cc");
    const uint64_t scaled_lo = n_lo << shift;
#else
    const uint128_t scaled_n = n << (a << 1);
    const uint64_t u = static_cast<uint64_t>(scaled_n >> 64);
    const uint64_t scaled_lo = static_cast<uint64_t>(scaled_n);
#endif

    const auto [isqu, remainder] = isqrt64_with_remainder(u);

    const uint64_t quotient =
        ((remainder << 31) | (scaled_lo >> 33)) / isqu;
    const uint64_t base = isqu << (32 - a);
    const uint64_t x = base + (quotient >> a);

    if (static_cast<uint128_t>(x) * x != n) [[likely]] {
        return false;
    }

    return is_perfect_square64(x);
}



// IEEE 754 binary64 を使った近似4乗根の計算に必要な条件
static_assert(sizeof(double) == sizeof(uint64_t));
static_assert(std::numeric_limits<double>::is_iec559);
static_assert(std::numeric_limits<double>::radix == 2);
static_assert(std::numeric_limits<double>::digits == 53);
static_assert(std::numeric_limits<double>::max_exponent == 1024);

// 合同式フィルタを省略した128-bit 4乗数判定
// 事前の合同式フィルタを通過する候補が多い場合に使用する
[[nodiscard]] inline bool is_perfect_fourth_power128_unfiltered(uint128_t n) noexcept {
    const uint64_t hi = static_cast<uint64_t>(n >> 64);
    if (hi == 0) {
        return is_perfect_fourth_power64(static_cast<uint64_t>(n));
    }

    // この範囲には128-bit 4乗数が存在しない
    if (hi == UINT64_MAX) [[unlikely]] {
        return false;
    }

    // n のビット長を求める
    const unsigned bit_length = 128u - static_cast<unsigned>(__builtin_clzll(hi));

    // 上位53-bitを取り出して正規化する
    const unsigned shift = bit_length - 53u;
    const unsigned q = shift >> 2;
    const unsigned t = shift & 3u;
    const uint64_t top = static_cast<uint64_t>(n >> shift);

    // 53-bit整数なので double で正確に表現できる
    const double top_d = static_cast<double>(top);

    // 指数部を変更して2^tを掛ける
    const uint64_t top_bits = std::bit_cast<uint64_t>(top_d) + (static_cast<uint64_t>(t) << 52);
    const double scaled_top = std::bit_cast<double>(top_bits);

    // 2回の平方根で4乗根を近似する
    const double root_small = sqrt_d(sqrt_d(scaled_top));

    // 指数部を変更して2^qを掛ける
    const uint64_t root_bits = std::bit_cast<uint64_t>(root_small) + (static_cast<uint64_t>(q) << 52);
    const double root_approx = std::bit_cast<double>(root_bits);

    // 最近接整数を候補とする
    const uint64_t r = static_cast<uint64_t>(root_approx + 0.5);

    // 128-bit整数の4乗根はUINT32_MAX以下
    if (r > UINT32_MAX) [[unlikely]] {
        return false;
    }

    // 4乗根候補を整数演算で厳密に検証する
    const uint64_t r2 = r * r;
    return static_cast<uint128_t>(r2) * r2 == n;
}


} // namespace fast_isqrt

#endif // FAST_ISQRT_HPP
