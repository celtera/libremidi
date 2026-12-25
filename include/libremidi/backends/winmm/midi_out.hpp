#pragma once
#include <libremidi/backends/winmm/config.hpp>
#include <libremidi/backends/winmm/helpers.hpp>
#include <libremidi/backends/winmm/observer.hpp>
#include <libremidi/detail/midi_out.hpp>

#include <chrono>
#include <memory>
#include <vector>

NAMESPACE_LIBREMIDI
{

class midi_out_winmm final
    : public midi1::out_api
    , public error_handler
{
public:
  struct
      : output_configuration
      , winmm_output_configuration
  {
  } configuration;

  midi_out_winmm(output_configuration&& conf, winmm_output_configuration&& apiconf)
      : configuration{std::move(conf), std::move(apiconf)}
  {
    this->client_open_ = stdx::error{};
  }

  ~midi_out_winmm() override { close_port(); }

  libremidi::API get_current_api() const noexcept override { return libremidi::API::WINDOWS_MM; }

  [[nodiscard]] stdx::error do_open(unsigned int portNumber)
  {
    if (outHandle)
      return std::errc::device_or_resource_busy;

    HMIDIOUT handle{};
    MMRESULT result = midiOutOpen(&handle, portNumber, 0, 0, CALLBACK_NULL);
    if (result != MMSYSERR_NOERROR)
    {
      libremidi_handle_error(
          configuration,
          "error creating Windows MM MIDI output "
          "port.");
      return from_mmerr(result);
    }

    outHandle = handle;
    return stdx::error{};
  }

  stdx::error open_port(const output_port& p, std::string_view) override
  {
    observer_winmm obs{{}, winmm_observer_configuration{}};
    auto ports = obs.get_output_ports();

    // First check with the display name, e.g. MIDI KEYBOARD 2 will match MIDI KEYBOARD 2
    for (auto& port : ports)
    {
      if (p.display_name == port.display_name)
        return do_open(port.port);
    }
    // If nothing is found, try to check with the raw name
    for (auto& port : ports)
    {
      if (p.port_name == port.port_name)
        return do_open(port.port);
    }
    libremidi_handle_error(configuration, "port not found: " + p.port_name);
    return std::errc::invalid_argument;
  }

  stdx::error close_port() override
  {
    if (!outHandle)
      return {};

    release_sysex();
    auto result = midiOutClose(outHandle);
    if (result == MIDIERR_STILLPLAYING)
    {
      // The driver still holds output buffers: get them back, then close.
      midiOutReset(outHandle);
      release_sysex();
      result = midiOutClose(outHandle);
    }

    // What the driver did not give back may still be read: leak it.
    (void)pending_sysex.release();

    // Never keep a handle that could not be closed: the port would stay
    // neither usable nor reopenable.
    outHandle = nullptr;
    if (result != MMSYSERR_NOERROR)
    {
      // The destructor has no other way to report it.
      libremidi_handle_warning(
          configuration,
          "error closing Windows MM MIDI output "
          "port (midiOutClose).");
      return from_mmerr(result);
    }
    return {};
  }

  stdx::error send_message(const unsigned char* message, size_t size) override
  {
    if (size == 0)
    {
      libremidi_handle_warning(configuration, "message argument is empty!");
      return std::errc::invalid_argument;
    }

    if (message[0] == 0xF0)
    {
      return send_sysex(message, size);
    }
    else
    { // Channel or system message.

      // Make sure the message size isn't too big.
      if (size > 3)
      {
        libremidi_handle_warning(
            configuration,
            "message size is greater than 3 bytes "
            "(and not sysex)!");
        return std::errc::message_size;
      }

      // Pack MIDI bytes into double word.
      DWORD packet;
      std::copy_n(message, size, (unsigned char*)&packet);

      // Send the message immediately.
      auto result = midiOutShortMsg(this->outHandle, packet);
      if (result != MMSYSERR_NOERROR)
      {
        libremidi_handle_error(configuration, "error sending MIDI message.");
        return from_mmerr(result);
      }
    }
    return stdx::error{};
  }

private:
  // The driver uses both until midiOutUnprepareHeader succeeds.
  struct sysex_buffer
  {
    MIDIHDR header{};
    std::vector<char> data;
  };

  stdx::error send_sysex(const unsigned char* message, size_t size)
  {
    // Do not pile up messages for a driver that is stuck.
    auto result = release_sysex();
    if (result == MIDIERR_STILLPLAYING)
    {
      libremidi_handle_error(
          configuration, "the driver is still sending a previous sysex message.");
      return std::errc::device_or_resource_busy;
    }
    if (result != MMSYSERR_NOERROR)
    {
      // For instance because the device was removed.
      libremidi_handle_error(configuration, "error releasing a previous sysex message.");
      return from_mmerr(result);
    }

    auto sysex = std::make_unique<sysex_buffer>();
    sysex->data.assign(message, message + size);
    MIDIHDR& header = sysex->header;
    header.lpData = sysex->data.data();
    header.dwBufferLength = static_cast<DWORD>(size);

    result = midiOutPrepareHeader(outHandle, &header, sizeof(MIDIHDR));
    if (result != MMSYSERR_NOERROR)
    {
      libremidi_handle_error(configuration, "error preparing sysex header.");
      return from_mmerr(result);
    }

    pending_sysex = std::move(sysex);
    result = midiOutLongMsg(outHandle, &header, sizeof(MIDIHDR));
    if (result != MMSYSERR_NOERROR)
    {
      // The driver did not queue the buffer, but it is still prepared.
      release_sysex();
      libremidi_handle_error(configuration, "error sending sysex message.");
      return from_mmerr(result);
    }

    // FIXME this can be made asynchronous... see Chrome source.
    const auto deadline = std::chrono::steady_clock::now() + sysex_timeout(size);
    while ((result = release_sysex()) == MIDIERR_STILLPLAYING)
    {
      if (std::chrono::steady_clock::now() >= deadline)
      {
        libremidi_handle_error(configuration, "timed out waiting for a sysex message to be sent.");
        return std::errc::timed_out;
      }
      Sleep(1);
    }

    if (result != MMSYSERR_NOERROR)
    {
      libremidi_handle_error(configuration, "error releasing a sysex message.");
      return from_mmerr(result);
    }
    return stdx::error{};
  }

  // Frees the pending sysex message, if the driver is done with it.
  MMRESULT release_sysex()
  {
    if (!pending_sysex)
      return MMSYSERR_NOERROR;
    const auto result
        = midiOutUnprepareHeader(outHandle, &pending_sysex->header, sizeof(MIDIHDR));
    if (result == MMSYSERR_NOERROR)
      pending_sysex.reset();
    return result;
  }

  // Twice the time that the message takes on a MIDI cable, 320 us per byte, and
  // some margin: only a driver that is stuck should reach it.
  static constexpr std::chrono::microseconds sysex_timeout(size_t size) noexcept
  {
    return std::chrono::seconds{2} + 2 * std::chrono::microseconds{320} * static_cast<std::int64_t>(size);
  }

  HMIDIOUT outHandle{}; // Null until midiOutOpen succeeds.

  // Null, unless the driver did not give a message back in time.
  std::unique_ptr<sysex_buffer> pending_sysex;
};

}
