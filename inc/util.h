#ifndef UTIL_H
#define UTIL_H

#include <cstdint>
#include <optional>

constexpr unsigned lg2(uint64_t n) { return n < 2 ? 0 : 1 + lg2(n / 2); }

constexpr uint64_t bitmask(std::size_t begin, std::size_t end = 0) { return ((1ull << (begin - end)) - 1) << end; }

constexpr uint64_t splice_bits(uint64_t upper, uint64_t lower, std::size_t bits) { return (upper & ~bitmask(bits)) | (lower & bitmask(bits)); }

template <typename T>
struct is_valid {
  using argument_type = T;
  is_valid() {}
  bool operator()(const argument_type& test) { return test.valid; }
};

template <typename T>
struct is_valid<std::optional<T>> {
  bool operator()(const std::optional<T>& test) { return test.has_value(); }
};

template <typename T>
struct eq_addr {
  using argument_type = T;
  const decltype(argument_type::address) val;
  const std::size_t shamt = 0;

  explicit eq_addr(decltype(argument_type::address) val) : val(val) {}
  eq_addr(decltype(argument_type::address) val, std::size_t shamt) : val(val), shamt(shamt) {}

  bool operator()(const argument_type& test)
  {
    is_valid<argument_type> validtest;
    return validtest(test) && (test.address >> shamt) == (val >> shamt);
  }
};

template <typename T, typename BIN, typename U = T, typename UN_T = is_valid<T>, typename UN_U = is_valid<U>>
struct invalid_is_minimal {
  bool operator()(const T& lhs, const U& rhs)
  {
    UN_T lhs_unary;
    UN_U rhs_unary;
    BIN cmp;

    return !lhs_unary(lhs) || (rhs_unary(rhs) && cmp(lhs, rhs));
  }
};

template <typename T, typename BIN, typename U = T, typename UN_T = is_valid<T>, typename UN_U = is_valid<U>>
struct invalid_is_maximal {
  bool operator()(const T& lhs, const U& rhs)
  {
    UN_T lhs_unary;
    UN_U rhs_unary;
    BIN cmp;

    return !rhs_unary(rhs) || (lhs_unary(lhs) && cmp(lhs, rhs));
  }
};

template <typename T, typename U = T>
struct cmp_event_cycle {
  bool operator()(const T& lhs, const U& rhs) { return lhs.event_cycle < rhs.event_cycle; }
};

template <typename T>
struct min_event_cycle : invalid_is_maximal<T, cmp_event_cycle<T>> {
};

template <typename T, typename U = T>
struct cmp_lru {
  bool operator()(const T& lhs, const U& rhs) { return lhs.lru < rhs.lru; }
};

/*
 * A comparator to determine the LRU element. To use this comparator, the type
 * must have a member variable named "lru" and have a specialization of
 * is_valid<>.
 *
 * To use:
 *     auto lru_elem = std::max_element(std::begin(set), std::end(set),
 * lru_comparator<BLOCK>());
 *
 * The MRU element can be found using std::min_element instead.
 */
template <typename T, typename U = T>
struct lru_comparator : invalid_is_maximal<T, cmp_lru<T, U>, U> {
  using first_argument_type = T;
  using second_argument_type = U;
};

/*
 * A functor to reorder elements to a new LRU order.
 * The type must have a member variable named "lru".
 *
 * To use:
 *     std::for_each(std::begin(set), std::end(set),
 * lru_updater<BLOCK>(hit_element));
 */
template <typename T>
struct lru_updater {
  const decltype(T::lru) val;
  explicit lru_updater(decltype(T::lru) val) : val(val) {}

  template <typename U>
  explicit lru_updater(U iter) : val(iter->lru)
  {
  }

  void operator()(T& x)
  {
    if (x.lru == val)
      x.lru = 0;
    else
      ++x.lru;
  }
};

template <typename T, typename U = T>
struct ord_event_cycle {
  using first_argument_type = T;
  using second_argument_type = U;
  bool operator()(const first_argument_type& lhs, const second_argument_type& rhs)
  {
    is_valid<first_argument_type> first_validtest;
    is_valid<second_argument_type> second_validtest;
    return !second_validtest(rhs) || (first_validtest(lhs) && lhs.event_cycle < rhs.event_cycle);
  }
};
// Saturating counter class with configurable width
template<unsigned WIDTH>
struct SaturatingCounter {
    uint64_t value;
    static constexpr uint64_t MAX_VALUE = (1ULL << WIDTH) - 1;

    // Constructor: inicializa a 0 por defecto
    SaturatingCounter() : value(0) {}
    SaturatingCounter(uint64_t init_val) : value(init_val > MAX_VALUE ? MAX_VALUE : init_val) {}

    // Operador de pre-incremento (++counter)
    SaturatingCounter& operator++() {
        if (value < MAX_VALUE) {
            value++;
        }
        return *this;
    }

    // Operador de post-incremento (counter++)
    SaturatingCounter operator++(int) {
        SaturatingCounter temp = *this;
        ++(*this);
        return temp;
    }

    // Operador de pre-decremento (--counter)
    SaturatingCounter& operator--() {
        if (value > 0) {
            value--;
        }
        return *this;
    }

    // Operador de post-decremento (counter--)
    SaturatingCounter operator--(int) {
        SaturatingCounter temp = *this;
        --(*this);
        return temp;
    }

    // Conversión implícita a uint64_t para comparaciones y lectura
    operator uint64_t() const { return value; }

    // Obtener el bit más significativo (MSB)
    // El MSB indica si el contador está en la mitad superior de su rango
    // Por ejemplo, con WIDTH=10, MAX=1023:
    //   - Si value >= 512 (mitad superior), MSB=1
    //   - Si value < 512 (mitad inferior), MSB=0
    // Útil para elegir entre dos políticas basándose en el contador
    bool msb() const {
        return (value >> (WIDTH - 1)) & 1;
    }

    // Resetear a valor específico
    void reset(uint64_t val = 0) {
        value = (val > MAX_VALUE) ? MAX_VALUE : val;
    }

    // Obtener el valor actual
    uint64_t get() const { return value; }
};
#endif
