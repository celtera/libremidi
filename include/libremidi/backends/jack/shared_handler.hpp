#pragma once
#if __has_include(<boost/lockfree/spsc_queue.hpp>)
  #include <libremidi/backends/jack/config.hpp>
  #include <libremidi/backends/jack/helpers.hpp>
  #include <libremidi/shared_context.hpp>

  #include <boost/lockfree/spsc_queue.hpp>

  #include <algorithm>
  #include <atomic>
  #include <list>
  #include <variant>

NAMESPACE_LIBREMIDI::jack
{

// Create a JACK client which will be shared across objects
struct shared_handler : public libremidi::shared_context
{
  const libjack& jack = libjack::instance();

  explicit shared_handler(std::string_view v)
  {
    midiin_callbacks.reserve(64);
    midiout_callbacks.reserve(64);

    jack_status_t status{};
    client = jack.client_open(v.data(), JackNoStartServer, &status);
    assert(client);
    assert(status == 0);
    jack.set_process_callback(client, +[](jack_nframes_t cnt, void* ctx) -> int {
      ((shared_handler*)ctx)->jack_callback(cnt);
      return 0;
    }, this);
  }

  virtual void start_processing() override { jack.activate(client); }
  virtual void stop_processing() override { jack.deactivate(client); }

  static shared_configurations make(std::string_view client_name)
  {
    auto clt = std::make_shared<shared_handler>(client_name);
    auto add_in_cb = [client = std::weak_ptr{clt}](libremidi::jack_callback cb) {
      if (auto clt = client.lock())
        clt->events.push({shared_handler::event_type::in_callback_added, std::move(cb)});
    };
    auto clear_in_cb = [client = std::weak_ptr{clt}](int64_t index) {
      if (auto clt = client.lock())
        clt->remove_callback(shared_handler::event_type::in_callback_removed, index);
    };
    auto add_out_cb = [client = std::weak_ptr{clt}](libremidi::jack_callback cb) {
      if (auto clt = client.lock())
        clt->events.push({shared_handler::event_type::out_callback_added, std::move(cb)});
    };
    auto clear_out_cb = [client = std::weak_ptr{clt}](int64_t index) {
      if (auto clt = client.lock())
        clt->remove_callback(shared_handler::event_type::out_callback_removed, index);
    };
    return {
        .context = clt,
        .observer = jack_observer_configuration{.context = clt->client},
        .in
        = jack_input_configuration{.context = clt->client, .set_process_func = add_in_cb, .clear_process_func = clear_in_cb},
        .out
        = jack_output_configuration{.context = clt->client, .set_process_func = add_out_cb, .clear_process_func = clear_out_cb},
    };
  }

  int jack_callback(jack_nframes_t cnt)
  {
    // 1. Process the events that will change the callback list
    event ev;
    while (events.pop(ev))
    {
      switch (ev.type)
      {
        case in_callback_added:
          midiin_callbacks.push_back(std::move(*get_if<libremidi::jack_callback>(&ev.payload)));
          break;
        case in_callback_removed:
          take_back(midiin_callbacks, **get_if<removed_callback*>(&ev.payload));
          break;
        case out_callback_added:
          midiout_callbacks.push_back(std::move(*get_if<libremidi::jack_callback>(&ev.payload)));
          break;
        case out_callback_removed:
          take_back(midiout_callbacks, **get_if<removed_callback*>(&ev.payload));
          break;
      }
    }

    for (auto& cb : midiin_callbacks)
      cb.callback(cnt);

    for (auto& cb : midiout_callbacks)
      cb.callback(cnt);

    return 0;
  }

  ~shared_handler()
  {
    jack.deactivate(client);
    jack.client_close(client);
  }

  jack_client_t* client{};

  // A callback owns memory: the process callback hands the ones it removes back through this,
  // for the thread that asked to free them.
  struct removed_callback
  {
    explicit removed_callback(int64_t t)
        : token{t}
    {
    }
    int64_t token{};
    libremidi::jack_callback callback{};
    std::atomic<bool> done{false};
  };
  std::list<removed_callback> removed;

  enum event_type
  {
    in_callback_added,
    in_callback_removed,
    out_callback_added,
    out_callback_removed,
  };
  struct event
  {
    event_type type;
    libremidi_variant_alias::variant<libremidi::jack_callback, removed_callback*> payload;
  };

  // Read once per cycle: many ports can be created or destroyed in between.
  boost::lockfree::spsc_queue<event> events{256};

  void remove_callback(event_type type, int64_t token)
  {
    removed.remove_if([](const removed_callback& r) { return r.done.load(); });
    auto& r = removed.emplace_back(token);
    if (!events.push({type, &r}))
      removed.pop_back();
  }

  static void take_back(std::vector<libremidi::jack_callback>& callbacks, removed_callback& r)
  {
    const auto it = std::find_if(
        callbacks.begin(), callbacks.end(), [&](const auto& cb) { return cb.token == r.token; });
    if (it != callbacks.end())
    {
      std::swap(r.callback, *it);
      callbacks.erase(it);
    }
    r.done.store(true);
  }

  std::vector<libremidi::jack_callback> midiin_callbacks;
  std::vector<libremidi::jack_callback> midiout_callbacks;
};
}
#endif
