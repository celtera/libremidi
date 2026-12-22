#pragma once

#include <libremidi/backends/jack/error_domain.hpp>
#include <libremidi/detail/midi_in.hpp>
#include <libremidi/detail/semaphore.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>

NAMESPACE_LIBREMIDI
{
struct jack_client
{
  const libjack& jack = libjack::instance();
  jack_client_t* client{};

  std::string get_port_display_name(jack_port_t* port) const
  {
    auto p1 = std::make_unique<char[]>(jack.port.name_size());
    auto p2 = std::make_unique<char[]>(jack.port.name_size());
    char* aliases[3] = {p1.get(), p2.get(), nullptr};
    int n = jack.port.get_aliases(port, aliases);
    if (n > 1)
    {
      return aliases[1];
    }
    else if (n > 0)
    {
      std::string str = aliases[0];
      if (str.starts_with("alsa_pcm:"))
        str.erase(0, strlen("alsa_pcm:"));
      return str;
    }
    else
    {
      const auto short_name = jack.port.short_name(port);
      if (short_name && strlen(short_name) > 0)
        return short_name;
      return jack.port.name(port);
    }
  }

  template <bool Input, libremidi::API Api>
  auto to_port_info(jack_client_t* client, jack_port_t* port) const
      -> std::conditional_t<Input, input_port, output_port>
  {
    return {{
        .api = Api,
        .client = reinterpret_cast<std::uintptr_t>(client),
        .port = 0,
        .manufacturer = "",
        .device_name = jack.get_client_name(client),
        .port_name = jack.port.name(port),
        .display_name = get_port_display_name(port),
    }};
  }

  template <bool Input, libremidi::API Api>
  auto get_ports(
      jack_client_t* client, const char* pattern, const char* type, const JackPortFlags flags,
      bool midi2) const noexcept -> std::vector<std::conditional_t<Input, input_port, output_port>>
  {
    std::vector<std::conditional_t<Input, input_port, output_port>> ret;

    if (!client)
      return {};

    const char** ports = jack.get_ports(client, pattern, type, flags);

    if (ports == nullptr)
      return {};

    int i = 0;
    while (ports[i] != nullptr)
    {
      // FIXME this does not take into account filtering sw / hw ports
      auto port = jack.port.by_name(client, ports[i]);
      if (port)
      {
        if (bool(midi2) == bool(jack.port.flags(port) & 0x20))
          ret.push_back(to_port_info<Input, Api>(client, port));
      }
      i++;
    }

    jack.free(ports);

    return ret;
  }
};

struct jack_helpers : jack_client
{
  // What the process callback needs to know whether it may touch the object.
  // The callback given to a shared client owns it too: the client may keep calling that callback
  // after the object is destroyed.
  struct port_state
  {
    std::atomic<jack_port_t*> port{nullptr};
    std::atomic<bool> in_cycle{false};
    std::atomic<std::thread::id> cycle_thread{};
    semaphore_pair_lock thread_lock;

    // True in a message callback: no cycle can end while this thread waits for it.
    bool on_cycle_thread() const noexcept
    {
      return cycle_thread.load() == std::this_thread::get_id();
    }

    // Once the port is null, waits for the cycle that may have read it before.
    // Polls, so that the process callback does not have to wake anyone up.
    void wait_for_cycle(std::chrono::steady_clock::time_point deadline) const
    {
      if (on_cycle_thread())
        return;
      while (in_cycle.load() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
  };

  struct port_handle
  {
    port_handle& operator=(jack_port_t* p)
    {
      impl->port.store(p);
      return *this;
    }

    operator jack_port_t*() const noexcept { return impl->port.load(); }

    std::shared_ptr<port_state> impl = std::make_shared<port_state>();
  } port;

  int64_t this_instance{};

  // What the process callback runs on each cycle, for both kinds of client.
  // self is only valid while the port is set: closing clears it, then waits for in_cycle.
  template <typename Self>
  static void run_cycle(port_state& state, Self* self, jack_nframes_t nf)
  {
    state.cycle_thread.store(std::this_thread::get_id());

    // Read first: the requests answered at the end are the ones whose changes this cycle saw.
    const auto request = state.thread_lock.begin_cycle();

    // Sequentially consistent, as in do_close_port: either this cycle sees that the port
    // is null, or the closing thread sees that this cycle is running.
    state.in_cycle.store(true);
    if (jack_port_t* port = state.port.load())
      self->process(port, nf);
    state.in_cycle.store(false);

    state.thread_lock.end_cycle(request);
  }

  jack_helpers()
  {
    static std::atomic_int64_t instance{};
    this_instance = ++instance;
  }

  template <typename Self>
  jack_status_t connect(Self& self)
  {
    auto& configuration = self.configuration;

    if (this->client)
      return jack_status_t{};

    // Initialize JACK client
    if (configuration.context)
    {
      if (!configuration.set_process_func)
        return JackFailure;

      configuration.set_process_func(
          {.token = this_instance,
           .callback = [state = this->port.impl, self = &self](jack_nframes_t nf) -> int {
        run_cycle(*state, self, nf);
        return 0;
      }});

      this->client = configuration.context;
      return jack_status_t{};
    }
    else
    {
      jack_status_t status{};
      this->client
          = jack.client_open(configuration.client_name.c_str(), JackNoStartServer, &status);
      if (this->client != nullptr)
      {
        if (status & JackNameNotUnique)
        {
          self.libremidi_handle_warning(
              self.configuration, "JACK client with the same name already exists, renamed.");
        }

        jack.set_process_callback(this->client, +[](jack_nframes_t nf, void* ctx) -> int {
          auto self = static_cast<Self*>(ctx);
          run_cycle(*self->port.impl, self, nf);
          return 0;
        }, &self);
        jack.activate(this->client);
      }
      return status;
    }
  }

  template <typename Self>
  void disconnect(Self& self)
  {
    if (self.configuration.context)
    {
      if (self.configuration.clear_process_func)
      {
        self.configuration.clear_process_func(this_instance);
      }
    }

    if (this->client && !self.configuration.context)
      jack.client_close(this->client);

    // A shared client keeps running: do not go away under a cycle that is using this object.
    this->port.impl->wait_for_cycle(std::chrono::steady_clock::time_point::max());

    self.client_open_ = std::errc::not_connected;
  }

  stdx::error create_local_port(
      const auto& self, std::string_view portName, const char* type, JackPortFlags flags)
  {
    // full name: "client_name:port_name\0"
    if (portName.empty())
      portName = flags & JackPortIsInput ? "i" : "o";

    if (self.configuration.client_name.size() + portName.size() + 2u
        >= static_cast<size_t>(jack.port.name_size()))
    {
      self.libremidi_handle_error(self.configuration, "port name length limit exceeded");
      return std::errc::invalid_argument;
    }

    if (!this->port)
    {
      this->port = jack.port.register_port(this->client, portName.data(), type, flags, 0);
    }

    if (!this->port)
    {
      self.libremidi_handle_error(self.configuration, "error creating port");
      return std::errc::operation_not_supported;
    }
    return stdx::error{};
  }

  // pending: whether an output still has messages to send
  template <typename Pending = bool (*)()>
  stdx::error do_close_port(Pending pending = [] { return false; })
  {
    using namespace std::literals;

    port_state& state = *this->port.impl;
    jack_port_t* port_ptr = state.port.load();
    if (port_ptr == nullptr)
      return stdx::error{};

    // 1. Let the cycles send the last messages of an output, then run once more: until its buffer
    //    is emptied, JACK hands the last events to the connected inputs again and again.
    if ((jack.port.flags(port_ptr) & JackPortIsOutput) && !state.on_cycle_thread())
    {
      const auto deadline = std::chrono::steady_clock::now() + 1s;
      while (state.thread_lock.prepare_release_client() && pending()
             && std::chrono::steady_clock::now() < deadline)
        ;
      state.thread_lock.prepare_release_client();
    }

    // 2. Ensure that the next cycles see the port as nullptr, and wait for the current one.
    //    Bounded, as its message callback may be waiting for something this thread holds.
    state.port.store(nullptr);
    state.wait_for_cycle(std::chrono::steady_clock::now() + 1s);

    // 3. Now we are sure that the client is not going to use the port anymore
    int err = jack.port.unregister(this->client, port_ptr);
    return from_errc(err);
  }
};

struct jack_queue
{
public:
  static constexpr auto size_sz = sizeof(int32_t);

  jack_queue() = default;
  jack_queue(const jack_queue&) = delete;
  jack_queue(jack_queue&&) = delete;
  jack_queue& operator=(const jack_queue&) = delete;

  jack_queue& operator=(jack_queue&& other) noexcept
  {
    ringbuffer = other.ringbuffer;
    ringbuffer_space = other.ringbuffer_space;
    other.ringbuffer = nullptr;
    return *this;
  }

  explicit jack_queue(int64_t sz) noexcept
  {
    ringbuffer = jack.ringbuffer.create(sz);
    ringbuffer_space = jack.ringbuffer.write_space(ringbuffer);
  }

  ~jack_queue() noexcept
  {
    if (ringbuffer)
      jack.ringbuffer.free(ringbuffer);
  }

  // Waits for the process callback to make space, but not forever: it does not run when the
  // client is not active, nor while it is itself the caller.
  stdx::error write(const unsigned char* data, int64_t sz) const noexcept
  {
    if (static_cast<std::size_t>(sz + size_sz) > ringbuffer_space)
      return std::errc::no_buffer_space;

    if (jack.ringbuffer.write_space(ringbuffer) < sz + size_sz)
    {
      if (reader.load() == std::this_thread::get_id())
        return std::errc::no_buffer_space;

      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
      while (jack.ringbuffer.write_space(ringbuffer) < sz + size_sz)
      {
        if (std::chrono::steady_clock::now() >= deadline)
          return std::errc::no_buffer_space;
        std::this_thread::yield();
      }
    }

    jack.ringbuffer.write(ringbuffer, reinterpret_cast<char*>(&sz), size_sz);
    jack.ringbuffer.write(ringbuffer, reinterpret_cast<const char*>(data), sz);

    return stdx::error{};
  }

  // Only when the process callback cannot run read() anymore.
  void clear() const noexcept
  {
    if (ringbuffer)
      jack.ringbuffer.read_advance(ringbuffer, jack.ringbuffer.read_space(ringbuffer));
  }

  void read(void* jack_events) const noexcept
  {
    reader.store(std::this_thread::get_id());
    int32_t sz;
    while (jack.ringbuffer.peek(ringbuffer, reinterpret_cast<char*>(&sz), size_sz) == size_sz
           && jack.ringbuffer.read_space(ringbuffer) >= size_sz + sz)
    {
      if (auto midi = jack.midi.event_reserve(jack_events, 0, sz))
      {
        jack.ringbuffer.read_advance(ringbuffer, size_sz);
        jack.ringbuffer.read(ringbuffer, reinterpret_cast<char*>(midi), sz);
      }
      else if (jack.midi.get_event_count(jack_events) > 0)
      {
        // This cycle's buffer is full: keep the rest, in order, for the next one.
        break;
      }
      else
      {
        // Larger than an empty buffer can ever hold: it would block the queue forever.
        jack.ringbuffer.read_advance(ringbuffer, size_sz + sz);
      }
    }
  }

  bool empty() const noexcept
  {
    return !ringbuffer || jack.ringbuffer.read_space(ringbuffer) == 0;
  }

  const libjack& jack = libjack::instance();
  jack_ringbuffer_t* ringbuffer{};
  std::size_t ringbuffer_space{}; // actual writable size, usually 1 less than ringbuffer
  mutable std::atomic<std::thread::id> reader{};
};

struct jack_midi1
{
  static constexpr const char* port_type = "8 bit raw midi";
};

struct jack_midi2
{
  static constexpr const char* port_type = "32 bit raw UMP";
};
}
