#include <libremidi/config.hpp>
#include <libremidi/backends/winmm/error_domain.hpp>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace
{
using callback = void(CALLBACK*)(HMIDIIN, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);

// A driver with a single device, that can refuse to close.
struct open_device
{
  callback function{};
  DWORD_PTR instance{};
  std::vector<MIDIHDR*> queued;
};
std::vector<open_device> devices;
MMRESULT close_result{MMSYSERR_NOERROR};
MMRESULT unprepare_result{MMSYSERR_NOERROR};
unsigned closed{}, requeued{};

HMIDIIN handle(std::size_t i) { return reinterpret_cast<HMIDIIN>(i + 1); }
open_device& get(HMIDIIN h) { return devices[reinterpret_cast<std::size_t>(h) - 1]; }

MMRESULT open_input(HMIDIIN* in, UINT, DWORD_PTR function, DWORD_PTR instance, DWORD)
{
  devices.push_back({reinterpret_cast<callback>(function), instance, {}});
  *in = handle(devices.size() - 1);
  return MMSYSERR_NOERROR;
}
MMRESULT close_input(HMIDIIN)
{
  if (close_result == MMSYSERR_NOERROR)
    ++closed;
  return close_result;
}
MMRESULT prepare(HMIDIIN, MIDIHDR* h, UINT)
{
  h->dwFlags |= MHDR_PREPARED;
  return MMSYSERR_NOERROR;
}
MMRESULT unprepare(HMIDIIN, MIDIHDR* h, UINT)
{
  if (unprepare_result == MMSYSERR_NOERROR)
    h->dwFlags &= ~DWORD(MHDR_PREPARED);
  return unprepare_result;
}
MMRESULT add_buffer(HMIDIIN h, MIDIHDR* hdr, UINT)
{
  get(h).queued.push_back(hdr);
  ++requeued;
  return MMSYSERR_NOERROR;
}
MMRESULT succeed(HMIDIIN) { return MMSYSERR_NOERROR; }

void send_note(std::size_t i, DWORD milliseconds = 0)
{
  devices[i].function(handle(i), MIM_DATA, devices[i].instance, 0x00403C90, milliseconds);
}
void send_sysex(std::size_t i)
{
  auto* hdr = devices[i].queued.back();
  devices[i].queued.pop_back();
  const unsigned char bytes[]{0xF0, 0x7D, 0xF7};
  std::copy_n(bytes, 3, reinterpret_cast<unsigned char*>(hdr->lpData));
  hdr->dwBytesRecorded = 3;
  devices[i].function(
      handle(i), MIM_LONGDATA, devices[i].instance, reinterpret_cast<DWORD_PTR>(hdr), 0);
}

int failures{};
void check(bool ok, const char* what)
{
  if (!ok)
  {
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
  }
}
}

// Compile the backend in its own test executable, without opening a user's device.
#define midiInOpen open_input
#define midiInClose close_input
#define midiInStart succeed
#define midiInStop succeed
#define midiInReset succeed
#define midiInPrepareHeader prepare
#define midiInUnprepareHeader unprepare
#define midiInAddBuffer add_buffer
#include <libremidi/backends/winmm/midi_in.hpp>

int main()
{
  using libremidi::from_mmerr;
  using libremidi::midi_in_winmm;
  const stdx::error ok{};
  unsigned messages{}, warnings{};
  midi_in_winmm* closing{};
  const auto conf = [&] {
    return libremidi::input_configuration{
        .on_message =
            [&](const libremidi::message&) {
      ++messages;
      if (closing)
        check(closing->close_port() == stdx::error{}, "close from the callback");
    },
        .on_warning = [&](auto&&...) { ++warnings; },
        .ignore_sysex = false};
  };

  {
    midi_in_winmm in{conf(), {}};
    check(in.do_open(0) == ok, "open");
    check(in.do_open(0) == std::errc::device_or_resource_busy, "open while open is refused");
    send_note(0);
    requeued = 0;
    send_sysex(0);
    check(messages == 2, "messages are received");
    check(requeued == 1, "a sysex buffer is queued again");
    check(in.close_port() == ok, "close");
    check(in.close_port() == ok, "second close is a no-op");
  }
  check(devices.size() == 1 && closed == 1 && warnings == 0, "one open, one close");

  // Closed from the callback, while a buffer is being read.
  {
    midi_in_winmm in{conf(), {}};
    check(in.do_open(0) == ok, "open");
    closing = &in;
    requeued = 0;
    send_sysex(1);
    closing = nullptr;
    check(requeued == 0, "a closed port does not queue buffers");
    check(in.do_open(0) == ok, "reopen after a close from the callback");
  }
  check(devices.size() == 3 && closed == 3 && warnings == 0, "both are closed");

  // The driver never lets go: the error is reported, the port is given up.
  devices.clear();
  closed = messages = 0;
  {
    midi_in_winmm in{conf(), {}};
    check(in.do_open(0) == ok, "open");
    close_result = unprepare_result = MIDIERR_STILLPLAYING;
    check(in.close_port() == from_mmerr(MIDIERR_STILLPLAYING), "a refused close is reported");
    check(warnings > 0, "a refused close is not silent");
    close_result = unprepare_result = MMSYSERR_NOERROR;
    check(in.do_open(0) == ok, "reopen after a refused close");

    // The first device still runs, with the callback and buffers it was given.
    if (devices.size() == 2)
    {
      requeued = 0;
      send_note(0);
      send_sysex(0);
      check(messages == 0 && requeued == 0, "the abandoned device is ignored");
      send_note(1);
      check(messages == 1, "the new device is heard");
    }
  }
  check(closed == 1, "the new device is closed");
  send_note(0);
  send_sysex(0);
  check(messages <= 1, "the abandoned device is ignored after the destruction");

  // Same thing, when only the destructor closes.
  devices.clear();
  messages = warnings = 0;
  {
    midi_in_winmm in{conf(), {}};
    check(in.do_open(0) == ok, "open");
    close_result = MMSYSERR_NOMEM;
  }
  send_note(0);
  send_sysex(0);
  check(messages == 0, "no message once destroyed");
  check(warnings == 1, "a refused close in the destructor is not silent");

  // The driver gives milliseconds in a DWORD_PTR: in nanoseconds, they leave its 32 bits
  // after 4294 ms.
  devices.clear();
  close_result = MMSYSERR_NOERROR;
  {
    std::vector<libremidi::timestamp> times;
    midi_in_winmm in{
        libremidi::input_configuration{
            .on_message = [&](const libremidi::message& m) { times.push_back(m.timestamp); },
            .timestamps = libremidi::timestamp_mode::Absolute},
        {}};
    check(in.do_open(0) == ok, "open");
    for (DWORD ms : {4294u, 4295u, 4294967295u})
      send_note(0, ms);
    check(
        times == std::vector<libremidi::timestamp>{4294000000, 4295000000, 4294967295000000},
        "timestamps in nanoseconds do not wrap");
  }

  if (failures == 0)
    std::puts("WinMM input: a device that refuses to close is given up safely");
  return failures == 0 ? 0 : 1;
}
