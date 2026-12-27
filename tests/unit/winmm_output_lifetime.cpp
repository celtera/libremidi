#include <libremidi/config.hpp>
#include <libremidi/backends/winmm/error_domain.hpp>

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace
{
unsigned opens{}, closes{}, resets{}, warnings{};
bool wrong_handle{};
int device{};
// Results of the next midiOutClose calls; success once exhausted.
std::vector<MMRESULT> close_results;

HMIDIOUT handle() { return reinterpret_cast<HMIDIOUT>(&device); }
MMRESULT open_output(HMIDIOUT* out, UINT id, DWORD_PTR, DWORD_PTR, DWORD)
{
  // The output parameter establishes ownership only on success.
  *out = handle();
  if (id != 0)
    return MMSYSERR_BADDEVICEID;
  ++opens;
  return MMSYSERR_NOERROR;
}
MMRESULT close_output(HMIDIOUT h)
{
  wrong_handle |= h != handle();
  const auto n = closes++;
  return n < close_results.size() ? close_results[n] : MMSYSERR_NOERROR;
}
MMRESULT unprepare_result{MMSYSERR_NOERROR};
bool reset_returns_buffers{};
MMRESULT reset_output(HMIDIOUT h)
{
  wrong_handle |= h != handle();
  ++resets;
  if (reset_returns_buffers)
    unprepare_result = MMSYSERR_NOERROR;
  return MMSYSERR_NOERROR;
}

// Headers prepared and not yet unprepared, and the result of midiOutLongMsg.
int prepared{};
MMRESULT long_msg_result{MMSYSERR_NOERROR};
MMRESULT prepare(HMIDIOUT, MIDIHDR*, UINT)
{
  ++prepared;
  return MMSYSERR_NOERROR;
}
MMRESULT unprepare(HMIDIOUT, MIDIHDR*, UINT)
{
  if (unprepare_result != MMSYSERR_NOERROR)
    return unprepare_result;
  --prepared;
  return MMSYSERR_NOERROR;
}
MIDIHDR* queued{};
MMRESULT long_msg(HMIDIOUT, MIDIHDR* h, UINT)
{
  queued = h;
  return long_msg_result;
}

void script(std::initializer_list<MMRESULT> results)
{
  opens = closes = resets = warnings = 0;
  close_results = results;
}

int failures{};
void check(bool ok, const char* what)
{
  if (!ok)
  {
    std::fprintf(stderr, "FAILED: %s (opens %u, closes %u, resets %u)\n", what, opens, closes, resets);
    ++failures;
  }
}
}

// Compile the backend in its own test executable, without opening a user's device.
#define midiOutOpen open_output
#define midiOutClose close_output
#define midiOutReset reset_output
#define midiOutPrepareHeader prepare
#define midiOutUnprepareHeader unprepare
#define midiOutLongMsg long_msg
#define midiOutGetNumDevs() 0u
#include <libremidi/backends/winmm/midi_out.hpp>
#undef midiOutOpen
#undef midiOutClose
#undef midiOutReset
#undef midiOutPrepareHeader
#undef midiOutUnprepareHeader
#undef midiOutLongMsg
#undef midiOutGetNumDevs

int main()
{
  using libremidi::from_mmerr;
  using libremidi::midi_out_winmm;
  const libremidi::output_configuration warn{.on_warning = [](auto&&...) { ++warnings; }};
  const auto conf = [&] { return libremidi::output_configuration{warn}; };
  const stdx::error ok{};

  script({});
  {
    midi_out_winmm unopened{{}, {}};
  }
  {
    midi_out_winmm missing{{}, {}};
    check(missing.open_port({}, {}) == std::errc::invalid_argument, "missing port is reported");
  }
  {
    midi_out_winmm failed{{}, {}};
    check(failed.do_open(1) != ok, "native open failure is reported");
  }
  check(closes == 0 && resets == 0, "no handle is closed before a successful open");

  script({});
  {
    midi_out_winmm opened{{}, {}};
    check(opened.do_open(0) == ok, "open");
    check(opened.do_open(0) == std::errc::device_or_resource_busy, "open while open is refused");
    check(opened.close_port() == ok, "close");
    check(opened.close_port() == ok, "second close is a no-op");
  }
  check(opens == 1 && closes == 1 && resets == 0, "one open, one close, no reset");

  // Pending buffers: reset once, then the close succeeds.
  script({MIDIERR_STILLPLAYING});
  {
    midi_out_winmm busy{conf(), {}};
    check(busy.do_open(0) == ok, "open");
    check(busy.close_port() == ok, "close succeeds after a reset");
    check(closes == 2 && resets == 1, "busy close: reset once, close twice");
    check(busy.do_open(0) == ok, "reopen after a busy close");
  }
  check(opens == 2 && closes == 3 && resets == 1, "busy close then reopen and destroy");
  check(warnings == 0, "a close that succeeds after the reset is not a warning");

  // The reset does not help: the error is reported, the handle is not kept.
  script({MIDIERR_STILLPLAYING, MIDIERR_STILLPLAYING});
  {
    midi_out_winmm stuck{conf(), {}};
    check(stuck.do_open(0) == ok, "open");
    check(stuck.close_port() == from_mmerr(MIDIERR_STILLPLAYING), "still playing is reported");
    check(closes == 2 && resets == 1, "one retry only");
    check(stuck.close_port() == ok, "nothing left to close");
    check(stuck.do_open(0) == ok, "reopen after a failed close");
  }
  check(opens == 2 && closes == 3 && resets == 1, "failed busy close never closes again");
  check(warnings == 1, "failed busy close warns once");

  // Any other close error: no reset, no retry, the object stays usable.
  script({MMSYSERR_NOMEM});
  {
    midi_out_winmm broken{conf(), {}};
    check(broken.do_open(0) == ok, "open");
    check(broken.close_port() == from_mmerr(MMSYSERR_NOMEM), "close error is reported");
    check(closes == 1 && resets == 0, "no reset for other errors");
    check(broken.do_open(0) == ok, "reopen after a close error");
    check(broken.close_port() == ok, "close after reopen");
  }
  check(opens == 2 && closes == 2 && resets == 0, "close error: no double close");
  check(warnings == 1, "close error warns once");

  script({MMSYSERR_INVALHANDLE});
  {
    midi_out_winmm invalid{{}, {}};
    check(invalid.do_open(0) == ok, "open");
    check(invalid.close_port() == from_mmerr(MMSYSERR_INVALHANDLE), "invalid handle is reported");
  }
  check(closes == 1 && resets == 0, "invalid handle is not closed again");

  // Destroyed while the driver still holds buffers.
  script({MIDIERR_STILLPLAYING});
  {
    midi_out_winmm busy{conf(), {}};
    check(busy.do_open(0) == ok, "open");
  }
  check(closes == 2 && resets == 1, "destructor resets a busy handle once");

  script({MIDIERR_STILLPLAYING, MIDIERR_STILLPLAYING});
  {
    midi_out_winmm stuck{conf(), {}};
    check(stuck.do_open(0) == ok, "open");
  }
  check(closes == 2 && resets == 1, "destructor gives up after one retry");
  check(warnings == 1, "a close failure in the destructor is not silent");

  // The header of a sysex does not stay prepared.
  script({});
  {
    midi_out_winmm sender{{}, {}};
    const unsigned char sysex[]{0xF0, 0x7D, 0xF7};
    check(sender.do_open(0) == ok, "open");
    check(sender.send_message(sysex, sizeof(sysex)) == ok, "sysex is sent");
    check(prepared == 0, "header unprepared after a sysex");
    long_msg_result = MIDIERR_NOTREADY;
    check(sender.send_message(sysex, sizeof(sysex)) == from_mmerr(MIDIERR_NOTREADY),
          "sysex failure is reported");
    check(prepared == 0, "header unprepared after a failed sysex");
  }

  // The driver keeps the message: the send ends, what it uses stays valid.
  const unsigned char sysex[]{0xF0, 0x7D, 0x01, 0xF7};
  const auto intact = [&] {
    return queued && queued->dwBufferLength == sizeof(sysex)
           && std::memcmp(queued->lpData, sysex, sizeof(sysex)) == 0;
  };
  script({MIDIERR_STILLPLAYING});
  prepared = 0;
  long_msg_result = MMSYSERR_NOERROR;
  {
    midi_out_winmm stuck{{}, {}};
    check(stuck.do_open(0) == ok, "open");
    unprepare_result = MIDIERR_STILLPLAYING;
    check(stuck.send_message(sysex, sizeof(sysex)) == std::errc::timed_out, "stuck sysex times out");
    check(intact(), "stuck sysex stays valid");
    check(stuck.send_message(sysex, sizeof(sysex)) == std::errc::device_or_resource_busy,
          "no other sysex while one is stuck");
    check(prepared == 1, "only one sysex is held");
    unprepare_result = MMSYSERR_NOERROR;
    check(stuck.send_message(sysex, sizeof(sysex)) == ok, "sysex once the driver has caught up");
    check(prepared == 0, "the late sysex is released");

    // The device disappears while it sends.
    unprepare_result = MMSYSERR_NODRIVER;
    check(stuck.send_message(sysex, sizeof(sysex)) == from_mmerr(MMSYSERR_NODRIVER),
          "sysex that cannot be released is reported");
    check(intact(), "sysex that cannot be released stays valid");
    check(stuck.send_message(sysex, sizeof(sysex)) == from_mmerr(MMSYSERR_NODRIVER),
          "the next sysex gives the error of the driver too, not busy");
    check(prepared == 1, "no other sysex while one cannot be released");
    reset_returns_buffers = true;
  }
  check(closes == 2 && resets == 1 && prepared == 0, "the reset of a busy close releases it");
  reset_returns_buffers = false;

  // Nothing helps: what the driver may still read outlives the port.
  script({MIDIERR_STILLPLAYING, MIDIERR_STILLPLAYING});
  {
    midi_out_winmm stuck{{}, {}};
    check(stuck.do_open(0) == ok, "open");
    unprepare_result = MMSYSERR_NODRIVER;
    check(stuck.send_message(sysex, sizeof(sysex)) != ok, "sysex failure is reported");
  }
  check(intact(), "the sysex is left to a driver that does not close");

  check(!wrong_handle, "only the owned handle is closed or reset");
  if (failures == 0)
    std::puts("WinMM output handle: closed once per successful open, never retained");
  return failures == 0 ? 0 : 1;
}
