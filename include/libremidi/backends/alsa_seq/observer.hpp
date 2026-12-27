#pragma once
#include <libremidi/backends/alsa_seq/config.hpp>
#include <libremidi/backends/alsa_seq/helpers.hpp>
#include <libremidi/backends/linux/helpers.hpp>
#include <libremidi/detail/midi_api.hpp>
#include <libremidi/detail/observer.hpp>

#include <alsa/asoundlib.h>

#if LIBREMIDI_HAS_UDEV
  #include <libremidi/backends/linux/udev.hpp>
#endif

#include <algorithm>
#include <map>
#include <optional>

NAMESPACE_LIBREMIDI::alsa_seq
{

struct client_info
{
  std::string client_name;
  int client_id{};
  std::optional<int> card{};
};

struct port_info
{
  std::string client_name;
  std::string port_name;
  int client{};
  int port{};
  int group{}; // UMP group, from 0
  bool is_input{};
  bool is_output{};
  std::optional<int> card{};
  libremidi::transport_type type{};
};

template <typename ConfigurationImpl>
class observer_impl
    : public observer_api
    , public alsa_data
    , public error_handler
{
public:
  struct
      : libremidi::observer_configuration
      , ConfigurationImpl
  {
  } configuration;

  explicit observer_impl(libremidi::observer_configuration&& conf, ConfigurationImpl&& apiconf)
      : configuration{std::move(conf), std::move(apiconf)}
  {
    using namespace std::literals;
    if (int err = init_client(configuration); err < 0)
    {
      libremidi_handle_error(
          this->configuration,
          "error creating ALSA sequencer client "
          "object.");
      return;
    }

    if (!configuration.has_callbacks())
      return;

    // Init with the existing ports
    init_all_ports();

    // Create the port to listen on the server events
    {
#if __has_include(<alsa/ump.h>)
      constexpr int midi2_cap
          = ConfigurationImpl::midi_version == 2 ? SND_SEQ_PORT_CAP_UMP_ENDPOINT : 0;
#else
      constexpr int midi2_cap = 0;
#endif

      constexpr int caps = SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_WRITE
                           | SND_SEQ_PORT_CAP_SUBS_READ | SND_SEQ_PORT_CAP_SUBS_WRITE | midi2_cap;
      int err = alsa_data::create_port(
          *this, "libremidi-observe", caps, SND_SEQ_PORT_TYPE_APPLICATION, false);
      if (err < 0)
      {
        libremidi_handle_error(this->configuration, "error creating ALSA sequencer port.");
        return;
      }
    }

    // Connect the ALSA server events to our port
    {
      int err
          = snd.seq.connect_from(seq, vport, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
      if (err < 0)
      {
        libremidi_handle_error(this->configuration, "error connecting to ALSA sequencer.");
        return;
      }
    }

    // Only once we listen: the events of a client which opens or closes while we
    // list are then in the queue. An event about what is already known is ignored.
    enumerate_endpoints();
  }

  std::optional<client_info>
  get_client_info(int client, snd_seq_client_info_t& cinfo) const noexcept
  {
    client_info p;
    p.client_id = client;

    if (auto name = snd.seq.client_info_get_name(&cinfo))
      p.client_name = name;

    if (int card = snd.seq.client_info_get_card(&cinfo); card >= 0)
      p.card = card;

    return p;
  }

  std::optional<port_info> get_info(
      int client, int port, snd_seq_client_info_t& cinfo,
      snd_seq_port_info_t& pinfo) const noexcept
  {
    const auto tp = snd.seq.port_info_get_type(&pinfo);
    const auto cap = snd.seq.port_info_get_capability(&pinfo);
    if ((cap & SND_SEQ_PORT_CAP_NO_EXPORT) != 0)
      return std::nullopt;

    port_info p;
    p.client = client;
    p.port = port;

    static constexpr auto virtual_port = SND_SEQ_PORT_TYPE_SOFTWARE | SND_SEQ_PORT_TYPE_SYNTHESIZER
                                         | SND_SEQ_PORT_TYPE_APPLICATION;

    // Classified first, filtered second, so that the transport is reported
    // whichever flag admitted the port. A client with none of these type bits
    // stays `unknown`, which is what admits it only under track_any.
    if (tp & SND_SEQ_PORT_TYPE_HARDWARE)
      p.type = libremidi::transport_type::hardware;
    else if (tp & virtual_port)
      p.type = libremidi::transport_type::software;

    if (!this->configuration.accepts(p.type))
      return {};

    if (auto name = snd.seq.client_info_get_name(&cinfo))
      p.client_name = name;

    if (auto name = snd.seq.port_info_get_name(&pinfo))
      p.port_name = name;

    if (int card = snd.seq.client_info_get_card(&cinfo); card >= 0)
      p.card = card;

    p.is_input = (cap & SND_SEQ_PORT_CAP_DUPLEX) | (cap & SND_SEQ_PORT_CAP_READ);
    p.is_output = (cap & SND_SEQ_PORT_CAP_DUPLEX) | (cap & SND_SEQ_PORT_CAP_WRITE);

#if LIBREMIDI_ALSA_HAS_UMP
    // ALSA counts the groups from 1. 0 is a port without a group, for which the
    // sequencer uses the first one.
    if (int group = snd.seq.port_info_get_ump_group(&pinfo); group > 0)
      p.group = group - 1;
#endif

    return p;
  }

  std::optional<port_info> get_info(int client, int port) const noexcept
  {
    snd_seq_client_info_t* cinfo;
    snd_seq_client_info_alloca(&cinfo);
    if (int err = snd.seq.get_any_client_info(seq, client, cinfo); err < 0)
      return std::nullopt;

    snd_seq_port_info_t* pinfo;
    snd_seq_port_info_alloca(&pinfo);
    if (int err = snd.seq.get_any_port_info(seq, client, port, pinfo); err < 0)
      return std::nullopt;

    return get_info(client, port, *cinfo, *pinfo);
  }

  template <bool Input>
  auto to_port_info(const port_info& p) const noexcept
      -> std::conditional_t<Input, input_port, output_port>
  {
    static_assert(sizeof(this->seq) <= sizeof(libremidi::client_handle));
    static_assert(sizeof(std::uintptr_t) <= sizeof(libremidi::client_handle));

    container_identifier container{};
    device_identifier device{};
    libremidi::transport_type type = p.type;
    std::string manufacturer;
    std::string product;
    std::string serial;
#if LIBREMIDI_HAS_UDEV
    if (p.card)
    {
      auto res = get_udev_soundcard_info(m_udev, *p.card);
      container = res.container;
      device = res.path;
      type = res.type;
      manufacturer = res.vendor;
      product = res.product;
      serial = res.serial;
    }
#endif
    return {
        {.api = get_current_api(),
         .client = std::uintptr_t(this->seq),
         .container = container,
         .device = device,
         .port = alsa_seq::seq_to_port_handle(p.client, p.port),
         .manufacturer = manufacturer,
         .product = product,
         .serial = serial,
         .device_name = p.client_name,
         .port_name = p.port_name,
         .display_name = p.port_name,
         .type = type}};
  }

  void init_all_ports()
  {
    alsa_seq::for_all_ports(
        snd, this->seq, [this](snd_seq_client_info_t& client, snd_seq_port_info_t& port) {
      int clt = snd.seq.client_info_get_client(&client);
      int pt = snd.seq.port_info_get_port(&port);
      register_port(clt, pt, configuration.notify_in_constructor);
    });
  }

  libremidi::API get_current_api() const noexcept override
  {
    if constexpr (ConfigurationImpl::midi_version == 1)
      return libremidi::API::ALSA_SEQ;
    else
      return libremidi::API::ALSA_SEQ_UMP;
  }

  std::vector<libremidi::input_port> get_input_ports() const noexcept override
  {
    std::vector<libremidi::input_port> ret;
    alsa_seq::for_all_ports(
        snd, this->seq, [this, &ret](snd_seq_client_info_t& client, snd_seq_port_info_t& port) {
      int clt = snd.seq.client_info_get_client(&client);
      int pt = snd.seq.port_info_get_port(&port);
      if (auto p = get_info(clt, pt, client, port))
        if (p->is_input)
          ret.push_back(to_port_info<true>(*p));
    });
    return ret;
  }

  std::vector<libremidi::output_port> get_output_ports() const noexcept override
  {
    std::vector<libremidi::output_port> ret;
    alsa_seq::for_all_ports(
        snd, this->seq, [this, &ret](snd_seq_client_info_t& client, snd_seq_port_info_t& port) {
      int clt = snd.seq.client_info_get_client(&client);
      int pt = snd.seq.port_info_get_port(&port);
      if (auto p = get_info(clt, pt, client, port))
        if (p->is_output)
          ret.push_back(to_port_info<false>(*p));
    });
    return ret;
  }

  // In ALSA, a given client is always a single endpoint
  void enumerate_endpoints()
  {
    alsa_seq::for_all_clients(snd, seq, [this](snd_seq_client_info_t& cinfo) {
      refresh_endpoint(
          snd.seq.client_info_get_client(&cinfo), configuration.notify_in_constructor);
    });
  }

  // Bring the known endpoint of a client up to date with its ports and blocks
  void refresh_endpoint(int client_id, bool notify)
  {
    // Skip our own client and the system client
    if (client_id == snd.seq.client_id(seq) || client_id == 0)
      return;

    auto info = make_endpoint(client_id);
    if (!info)
    {
      // Either the client is gone, or it does not have any port yet
      unregister_client(client_id);
      return;
    }

    auto it = find_endpoint(client_id);
    if (it == m_known_endpoints.end())
    {
      m_known_endpoints.push_back(*info);
      if (notify && configuration.endpoint_added)
        configuration.endpoint_added(*info);
    }
    else if (*it != *info)
    {
      *it = *info;
      if (notify && configuration.endpoint_updated)
        configuration.endpoint_updated(*info);
    }
  }

  void unregister_client(int client_id)
  {
    auto it = find_endpoint(client_id);
    if (it == m_known_endpoints.end())
      return;

    auto info = std::move(*it);
    m_known_endpoints.erase(it);
    if (configuration.endpoint_removed)
      configuration.endpoint_removed(info);
  }

  std::vector<ump_endpoint_info>::iterator find_endpoint(int client_id)
  {
    return std::find_if(
        m_known_endpoints.begin(), m_known_endpoints.end(), [&](const ump_endpoint_info& ep) {
      auto id = get_if<std::uint64_t>(&ep.endpoint_id);
      return id && *id == std::uint64_t(client_id);
    });
  }

  std::vector<ump_endpoint_info> get_endpoints() const noexcept override
  {
    std::vector<ump_endpoint_info> ret;
    if (!seq)
      return ret;

    alsa_seq::for_all_clients(snd, seq, [&](snd_seq_client_info_t& cinfo) {
      const int client_id = snd.seq.client_info_get_client(&cinfo);
      if (client_id != snd.seq.client_id(seq))
        if (auto info = make_endpoint(client_id))
          ret.push_back(std::move(*info));
    });
    return ret;
  }

  std::optional<ump_endpoint_info> make_endpoint(int client_id) const
  {
    snd_seq_client_info_t* cinfo{};
    snd_seq_client_info_alloca(&cinfo);
    if (snd.seq.get_any_client_info(seq, client_id, cinfo) < 0)
      return {};

    auto client = get_client_info(client_id, *cinfo);
    if (!client)
      return {};

    std::vector<port_info> ports;
    alsa_seq::for_all_ports(snd, seq, client_id, [&](snd_seq_port_info_t& pinfo) {
      if (auto port = get_info(client_id, snd.seq.port_info_get_port(&pinfo), *cinfo, pinfo))
        ports.push_back(*port);
    });
    if (ports.empty())
      return {};

    ump_endpoint_info ep;
    ep.api = get_current_api();
    ep.endpoint_id = std::uint64_t(client_id);
    ep.name = client->client_name;
    ep.client = std::uintptr_t(this->seq);
    ep.transport = ports.front().type;

#if LIBREMIDI_HAS_UDEV
    if (client->card)
    {
      auto res = get_udev_soundcard_info(m_udev, *client->card);
      ep.container = res.container;
      ep.device = res.path;
      ep.transport = res.type;
      ep.manufacturer = res.vendor;
      ep.product_instance_id = res.serial;
    }
#endif

    if (!read_ump_endpoint(client_id, ep))
    {
      // The client did not declare any endpoint, but it can still use MIDI 2.
      // The sequencer converts what the clients exchange to their own protocol.
      const auto protocol = client_protocol(*cinfo);
      ep.supported_protocols = protocol;
      ep.active_protocol = protocol;
      simulate_function_blocks(ports, ep);
    }
    ep.display_name = ep.name;
    return ep;
  }

  midi_protocol client_protocol([[maybe_unused]] const snd_seq_client_info_t& cinfo) const noexcept
  {
#if LIBREMIDI_ALSA_HAS_UMP
    if (snd.seq.client_info_get_midi_version(&cinfo) == SND_SEQ_CLIENT_UMP_MIDI_2_0)
      return midi_protocol::midi2;
#endif
    return midi_protocol::midi1;
  }

  // Function blocks as declared by an UMP client. False for the other clients.
  bool read_ump_endpoint(
      [[maybe_unused]] int client_id, [[maybe_unused]] ump_endpoint_info& ep) const
  {
#if LIBREMIDI_ALSA_HAS_UMP
    if (!snd.ump.available)
      return false;

    snd_ump_endpoint_info_t* info{};
    snd_ump_endpoint_info_alloca(&info);
    if (snd.seq.get_ump_endpoint_info(seq, client_id, info) < 0)
      return false;

    if (auto name = snd.ump.endpoint_info_get_name(info); name && *name)
      ep.name = name;
    if (auto product = snd.ump.endpoint_info_get_product_id(info); product && *product)
      ep.product_instance_id = product;

    const auto protocols = [](unsigned int bits) {
      return static_cast<midi_protocol>(
          ((bits & SND_UMP_EP_INFO_PROTO_MIDI1) ? int(midi_protocol::midi1) : 0)
          | ((bits & SND_UMP_EP_INFO_PROTO_MIDI2) ? int(midi_protocol::midi2) : 0));
    };
    const unsigned int caps = snd.ump.endpoint_info_get_protocol_caps(info);
    ep.supported_protocols = protocols(caps);
    ep.active_protocol = protocols(snd.ump.endpoint_info_get_protocol(info));
    ep.jr_timestamps.can_transmit = caps & SND_UMP_EP_INFO_PROTO_JRTS_TX;
    ep.jr_timestamps.can_receive = caps & SND_UMP_EP_INFO_PROTO_JRTS_RX;

    const unsigned int version = snd.ump.endpoint_info_get_version(info);
    ep.version = {static_cast<uint8_t>(version >> 8), static_cast<uint8_t>(version & 0xFF)};

    // All zero when the endpoint did not tell its identity
    midi_device_identity identity;
    identity.manufacturer_id = snd.ump.endpoint_info_get_manufacturer_id(info);
    identity.family_id = static_cast<uint16_t>(snd.ump.endpoint_info_get_family_id(info));
    identity.model_id = static_cast<uint16_t>(snd.ump.endpoint_info_get_model_id(info));
    if (auto rev = snd.ump.endpoint_info_get_sw_revision(info))
      std::copy_n(rev, 4, identity.software_revision.begin());
    if (identity != midi_device_identity{})
      ep.device_identity = identity;

    ep.static_function_blocks
        = snd.ump.endpoint_info_get_flags(info) & SND_UMP_EP_INFO_STATIC_BLOCKS;

    snd_ump_block_info_t* block{};
    snd_ump_block_info_alloca(&block);
    const int blocks = snd.ump.endpoint_info_get_num_blocks(info);
    for (int i = 0; i < blocks; i++)
    {
      if (snd.seq.get_ump_block_info(seq, client_id, i, block) < 0)
        continue;

      function_block_info fb;
      fb.block_id = static_cast<uint8_t>(snd.ump.block_info_get_block_id(block));
      fb.active = snd.ump.block_info_get_active(block);
      const unsigned int flags = snd.ump.block_info_get_flags(block);
      fb.is_midi1 = flags & SND_UMP_BLOCK_IS_MIDI1;
      fb.is_low_speed = flags & SND_UMP_BLOCK_IS_LOWSPEED;
      // Same values as in the UMP specification
      fb.direction
          = static_cast<function_block_direction>(snd.ump.block_info_get_direction(block));
      fb.ui_hint = static_cast<function_block_ui_hint>(snd.ump.block_info_get_ui_hint(block));
      fb.groups.first_group = static_cast<uint8_t>(snd.ump.block_info_get_first_group(block));
      fb.groups.num_groups = static_cast<uint8_t>(snd.ump.block_info_get_num_groups(block));
      fb.midi_ci_version = static_cast<uint8_t>(snd.ump.block_info_get_midi_ci_version(block));
      fb.max_sysex8_streams = static_cast<uint8_t>(snd.ump.block_info_get_sysex8_streams(block));
      if (auto name = snd.ump.block_info_get_name(block))
        fb.name = name;
      ep.function_blocks.push_back(std::move(fb));
    }
    return true;
#else
    return false;
#endif
  }

  // No UMP endpoint: make one function block per port, on the group of the port
  static void simulate_function_blocks(const std::vector<port_info>& ports, ump_endpoint_info& ep)
  {
    for (const auto& port : ports)
    {
      // Skip ports with no direction
      if (!port.is_input && !port.is_output)
        continue;

      function_block_info fb;
      fb.block_id = static_cast<uint8_t>(ep.function_blocks.size());
      fb.active = true;
      fb.is_midi1 = ep.active_protocol == midi_protocol::midi1;
      fb.name = port.port_name;

      // An input for us is a port which sends, thus an output of the endpoint
      if (port.is_input && port.is_output)
      {
        fb.direction = function_block_direction::bidirectional;
        fb.ui_hint = function_block_ui_hint::both;
      }
      else if (port.is_input)
      {
        fb.direction = function_block_direction::output;
        fb.ui_hint = function_block_ui_hint::sender;
      }
      else
      {
        fb.direction = function_block_direction::input;
        fb.ui_hint = function_block_ui_hint::receiver;
      }

      fb.groups.first_group = static_cast<uint8_t>(port.group);
      fb.groups.num_groups = 1;
      ep.function_blocks.push_back(std::move(fb));
    }
  }

  void register_port(int client, int port, bool notify)
  {
    auto pp = get_info(client, port);
    if (!pp)
      return;
    auto& p = *pp;
    if (p.client == snd.seq.client_id(seq))
      return;

    m_knownClients[{p.client, p.port}] = p;
    if (notify)
    {
      if (p.is_input && configuration.input_added)
      {
        configuration.input_added(to_port_info<true>(p));
      }

      if (p.is_output && configuration.output_added)
      {
        configuration.output_added(to_port_info<false>(p));
      }
    }
  }

  void unregister_port(int client, int port)
  {
    auto it = m_knownClients.find({client, port});
    if (it != m_knownClients.end())
    {
      auto p = it->second;
      m_knownClients.erase(it);

      if (p.is_input && configuration.input_removed)
      {
        configuration.input_removed(to_port_info<true>(p));
      }

      if (p.is_output && configuration.output_removed)
      {
        configuration.output_removed(to_port_info<false>(p));
      }
    }
  }

  void handle_event_direct(const snd_seq_event_t& ev)
  {
    switch (ev.type)
    {
      case SND_SEQ_EVENT_CLIENT_START: {
        this->refresh_endpoint(ev.data.addr.client, true);
        break;
      }
      case SND_SEQ_EVENT_CLIENT_EXIT: {
        this->unregister_client(ev.data.addr.client);
        break;
      }
      case SND_SEQ_EVENT_CLIENT_CHANGE: {
        this->refresh_endpoint(ev.data.addr.client, true);
        break;
      }
#if LIBREMIDI_ALSA_HAS_UMP_SEQ_EVENTS
      case SND_SEQ_EVENT_UMP_EP_CHANGE:
      case SND_SEQ_EVENT_UMP_BLOCK_CHANGE: {
        this->refresh_endpoint(ev.data.ump_notify.client, true);
        break;
      }
#endif
      case SND_SEQ_EVENT_PORT_START: {
        this->register_port(ev.data.addr.client, ev.data.addr.port, true);
        // A client only makes an endpoint once it has ports
        this->refresh_endpoint(ev.data.addr.client, true);
        break;
      }
      case SND_SEQ_EVENT_PORT_EXIT: {
        this->unregister_port(ev.data.addr.client, ev.data.addr.port);
        this->refresh_endpoint(ev.data.addr.client, true);
        break;
      }
      case SND_SEQ_EVENT_PORT_CHANGE:
        this->refresh_endpoint(ev.data.addr.client, true);
        break;
      default:
        break;
    }
  }

  ~observer_impl()
  {
    if (seq)
    {
      if (vport)
        snd.seq.delete_port(seq, vport);

      if (!configuration.context)
        snd.seq.close(seq);
    }
  }

private:
  std::map<std::pair<int, int>, port_info> m_knownClients;

  std::vector<ump_endpoint_info> m_known_endpoints;

#if LIBREMIDI_HAS_UDEV
  udev_helper m_udev{};
#endif
};

template <typename ConfigurationImpl>
class observer_threaded : public observer_impl<ConfigurationImpl>
{
public:
  observer_threaded(libremidi::observer_configuration&& conf, ConfigurationImpl&& apiconf)
      : observer_impl<ConfigurationImpl>{std::move(conf), std::move(apiconf)}
  {
    // A snapshot has no announce subscription and needs no polling thread.
    if (!this->seq || !this->configuration.has_callbacks())
      return;

    // Create relevant descriptors
    auto& snd = alsa_data::snd;

    // 1. Descriptor count
    const auto n = snd.seq.poll_descriptors_count(this->seq, POLLIN);
    int total_descriptors = n;
    total_descriptors++; // eventfd for terminating the thread

    // 2. Create storage
    descriptors.resize(total_descriptors);

    // 3. Store descriptors
    snd.seq.poll_descriptors(this->seq, descriptors.data(), n, POLLIN);
    descriptors[n] = this->termination_event;

    // Start the listening thread
    thread = std::thread{[this, n] {
      auto& snd = alsa_data::snd;
      const auto period
          = std::chrono::duration_cast<std::chrono::milliseconds>(this->configuration.poll_period)
                .count();
      for (;;)
      {
        int err = poll(descriptors.data(), descriptors.size(), static_cast<int32_t>(period));
        if (err >= 0)
        {
          // We got our stop-thread signal
          if (descriptors[n].revents & POLLIN)
            break;

          // Put ALSA event in our queue
          snd_seq_event_t* ev{};
          event_handle handle{snd};
          while (snd.seq.event_input(this->seq, &ev) >= 0)
          {
            handle.reset(ev);
            this->handle_event_delayed(*ev);
          }

          // Process the events in a deferred way.
          // This is because udev takes some milliseconds to populate its field after a
          // port was added
          auto tm = std::chrono::steady_clock::now();
          for (auto it = queued_events.begin(); it != queued_events.end();)
          {
            if ((tm - it->second) >= this->configuration.poll_period)
            {
              this->handle_event_direct(it->first);
              it = queued_events.erase(it);
            }
            else
            {
              break;
            }
          }
        }
      }
    }};
  }

  void handle_event_delayed(const snd_seq_event_t& ev)
  {
    switch (ev.type)
    {
      case SND_SEQ_EVENT_CLIENT_START:
      case SND_SEQ_EVENT_CLIENT_EXIT:
      case SND_SEQ_EVENT_CLIENT_CHANGE:

#if LIBREMIDI_ALSA_HAS_UMP_SEQ_EVENTS
      case SND_SEQ_EVENT_UMP_EP_CHANGE:
      case SND_SEQ_EVENT_UMP_BLOCK_CHANGE:
#endif

      case SND_SEQ_EVENT_PORT_START:
      case SND_SEQ_EVENT_PORT_EXIT:
      case SND_SEQ_EVENT_PORT_CHANGE:
        queued_events.emplace_back(ev, std::chrono::steady_clock::now());
        break;
      default:
        break;
    }
  }

  ~observer_threaded()
  {
    termination_event.notify();

    if (thread.joinable())
      thread.join();
  }

  eventfd_notifier termination_event{};
  std::thread thread;
  std::vector<pollfd> descriptors;
  std::vector<std::pair<snd_seq_event_t, std::chrono::steady_clock::time_point>> queued_events;
};

template <typename ConfigurationImpl>
class observer_manual : public observer_impl<ConfigurationImpl>
{
public:
  observer_manual(libremidi::observer_configuration&& conf, ConfigurationImpl&& apiconf)
      : observer_impl<ConfigurationImpl>{std::move(conf), std::move(apiconf)}
  {
    if (!this->seq)
      return;
    this->configuration.manual_poll(
        poll_parameters{.addr = this->vaddr, .callback = [this](const auto& v) {
      this->handle_event_direct(v);
      return 0;
    }});
  }

  ~observer_manual()
  {
    if (this->seq)
      this->configuration.stop_poll(this->vaddr);
  }
};
}

NAMESPACE_LIBREMIDI
{
template <>
inline std::unique_ptr<observer_api>
make<alsa_seq::observer_impl<alsa_seq::observer_configuration>>(
    libremidi::observer_configuration&& conf, libremidi::alsa_seq::observer_configuration&& api)
{
  if (api.manual_poll)
    return std::make_unique<alsa_seq::observer_manual<alsa_seq::observer_configuration>>(
        std::move(conf), std::move(api));
  else
    return std::make_unique<alsa_seq::observer_threaded<alsa_seq::observer_configuration>>(
        std::move(conf), std::move(api));
}
}
