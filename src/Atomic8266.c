// The ESP8266 toolchain has no libatomic: std::atomic loads and stores compile inline, but
// read-modify-write operations (exchange, fetch_add) are calls to these. The chip has one core, so
// masking interrupts around the access makes it atomic.
#ifdef ESP8266

#include <Arduino.h>

#define ATOMIC_RMW(type, ptr, expr) \
  uint32_t ps = xt_rsil(15); \
  type old = *(volatile type *)(ptr); \
  *(volatile type *)(ptr) = (expr); \
  xt_wsr_ps(ps); \
  return old

uint8_t __atomic_exchange_1(volatile void *ptr, uint8_t value, int order) {
  (void)order;
  ATOMIC_RMW(uint8_t, ptr, value);
}

uint32_t __atomic_exchange_4(volatile void *ptr, uint32_t value, int order) {
  (void)order;
  ATOMIC_RMW(uint32_t, ptr, value);
}

uint32_t __atomic_fetch_add_4(volatile void *ptr, uint32_t value, int order) {
  (void)order;
  ATOMIC_RMW(uint32_t, ptr, old + value);
}

uint32_t __atomic_fetch_sub_4(volatile void *ptr, uint32_t value, int order) {
  (void)order;
  ATOMIC_RMW(uint32_t, ptr, old - value);
}

#endif
