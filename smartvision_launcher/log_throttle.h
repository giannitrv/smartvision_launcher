#ifndef LOG_THROTTLE_H
#define LOG_THROTTLE_H

#include <chrono>
#include <cstdint>

// Limits a message that can repeat at high rate (e.g. every 20 ms) to one log
// line every intervalMs, counting the occurrences that were not logged.
//
//   if (throttle.shouldLog()) {
//     std::cerr << "write failed (" << throttle.suppressed() << " more)\n";
//   }
//
// Not thread-safe: use one instance per thread.
class LogThrottle {
public:
  // C++: ": intervalMs(...)" = initializer list, runs before the body
  explicit LogThrottle(int64_t intervalMs) : intervalMs(intervalMs) {}

  // True if the message must be logged now
  bool shouldLog() {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    if (first || now - lastLogMs >= intervalMs) {
      first = false;
      lastLogMs = now;
      lastSuppressed = pending;
      pending = 0;
      return true;
    }
    pending++;
    return false;
  }

  // Occurrences not logged before the last shouldLog() that returned true
  unsigned suppressed() const { return lastSuppressed; }

  // The next occurrence is logged immediately (e.g. after a recovery)
  void reset() {
    first = true;
    pending = 0;
  }

private:
  int64_t intervalMs;
  int64_t lastLogMs{0};
  bool first{true};
  unsigned pending{0};
  unsigned lastSuppressed{0};
};

#endif // LOG_THROTTLE_H
