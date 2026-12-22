#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <semaphore>

// Lets a thread wait until a periodic callback has run once more:
// what the thread changed before asking is then visible to the callback,
// and what the callback was using before can be released.
struct semaphore_pair_lock
{
  std::atomic<std::uint64_t> requested{0};
  std::atomic<std::uint64_t> acknowledged{0};
  std::counting_semaphore<> wakeup{0};

  // When the last cycle started, or this object was created
  std::atomic<std::chrono::steady_clock::rep> last_cycle{now()};

  static std::chrono::steady_clock::rep now() noexcept
  {
    return std::chrono::steady_clock::now().time_since_epoch().count();
  }

  // Called by the thread that releases the resource. Returns whether the callback answered.
  // Gives up one second after the last cycle, not after the call: when the callback
  // does not run anymore, releasing many resources does not wait again for each of them.
  bool prepare_release_client()
  {
    using namespace std::literals;
    using clock = std::chrono::steady_clock;

    const auto request = this->requested.fetch_add(1, std::memory_order_acq_rel) + 1;

    // A wake-up can answer an earlier request that timed out: check which one it was.
    while (this->acknowledged.load(std::memory_order_acquire) < request)
    {
      const auto last = this->last_cycle.load(std::memory_order_acquire);
      if (!this->wakeup.try_acquire_until(clock::time_point{clock::duration{last}} + 1s)
          && this->last_cycle.load(std::memory_order_acquire) == last)
        return this->acknowledged.load(std::memory_order_acquire) >= request;
    }
    return true;
  }

  // Called by the callback when a cycle starts, before it reads what the other thread changes...
  std::uint64_t begin_cycle() noexcept
  {
    this->last_cycle.store(now(), std::memory_order_release);
    return this->requested.load(std::memory_order_acquire);
  }

  // ... and when it ends: only the requests made before the cycle started are answered.
  // Does nothing unless someone waits.
  void end_cycle(std::uint64_t request)
  {
    if (this->acknowledged.load(std::memory_order_relaxed) != request)
    {
      this->acknowledged.store(request, std::memory_order_release);
      this->wakeup.release();
    }
  }

  void check_client_released() { end_cycle(begin_cycle()); }
};
