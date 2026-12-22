// The queue between the senders and the JACK process callback. Needs libjack, not a server.
#include "../include_catch.hpp"

#include <libremidi/backends/jack.hpp>

#include <chrono>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
constexpr auto no_space = std::errc::no_buffer_space;

// Until it is full: returns the number of messages that fit.
int fill(const libremidi::jack_queue& queue, const std::vector<unsigned char>& message)
{
  int count = 0;
  while (!queue.write(message.data(), message.size()).is_set())
    ++count;
  return count;
}
}

TEST_CASE("a full JACK queue fails instead of waiting forever", "[jack]")
{
  if (!libremidi::jack_backend::available())
    SKIP("libjack is not installed");

  libremidi::jack_queue queue{1024};
  const std::vector<unsigned char> message(100, 0x11);
  const std::vector<unsigned char> huge(2000, 0x11);
  CHECK(queue.write(huge.data(), huge.size()) == no_space);

  // No process callback runs.
  const auto start = std::chrono::steady_clock::now();
  const int fitting = fill(queue, message);
  CHECK(std::chrono::steady_clock::now() - start < 10s);
  CHECK(fitting == 1023 / 104);

  // It can be used again once it has space.
  queue.clear();
  CHECK_FALSE(queue.write(message.data(), message.size()).is_set());
}

TEST_CASE("a cleared JACK queue sends nothing", "[jack]")
{
  if (!libremidi::jack_backend::available())
    SKIP("libjack is not installed");

  libremidi::jack_queue queue{1024};
  const unsigned char message[]{0x90, 60, 100};
  REQUIRE_FALSE(queue.write(message, sizeof(message)).is_set());
  queue.clear();
  CHECK(libremidi::libjack::instance().ringbuffer.read_space(queue.ringbuffer) == 0);
  queue.clear();
}

TEST_CASE("a send from the process callback does not wait for it", "[jack]")
{
  if (!libremidi::jack_backend::available())
    SKIP("libjack is not installed");

  libremidi::jack_queue queue{1024};
  const std::vector<unsigned char> message(100, 0x11);
  queue.read(nullptr); // Empty: this only tells which thread runs the process callback.
  const auto start = std::chrono::steady_clock::now();
  fill(queue, message);
  CHECK(std::chrono::steady_clock::now() - start < 500ms);
}
