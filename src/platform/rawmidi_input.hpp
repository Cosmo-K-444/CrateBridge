#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/error.hpp"
#include "platform/control_map.hpp"

namespace cratebridge {

struct RawMidiPortInfo {
  std::string device_id;
  std::string name;
  bool preferred_mpc_private = false;
};

// Minimal non-blocking ALSA RawMIDI listener for MPC hardware controls
// (buttons, encoders, Q-Links, pads arrive on "Virtual RawMIDI" / "... Private",
// NOT evdev). Logs all discovered ports and unmapped MIDI messages honestly;
// never guesses unverified MPC CC/note numbers.
class RawMidiInput {
 public:
  RawMidiInput() = default;
  ~RawMidiInput();

  RawMidiInput(const RawMidiInput&) = delete;
  RawMidiInput& operator=(const RawMidiInput&) = delete;

  static std::vector<RawMidiPortInfo> enumerate_input_ports();

  Error open_preferred();
  void close();
  bool is_open() const { return handle_ != nullptr; }
  std::string active_port_name() const { return active_name_; }

  // Drains pending MIDI bytes and returns any decoded Q9 MappedEvents.
  std::vector<MappedEvent> poll_events();

  // Pure parser helper (unit-testable on any host without ALSA).
  std::vector<MappedEvent> feed_bytes(const std::uint8_t* data, std::size_t len);

  // Recent unmapped MIDI messages for the Settings / Diagnostics view.
  std::vector<std::string> recent_unmapped(std::size_t max_count = 16) const;

 private:
  void* handle_ = nullptr;  // snd_rawmidi_t* when CRATEBRIDGE_HAVE_ALSA == 1
  std::string active_name_;
  bool shift_held_ = false;
  std::uint8_t running_status_ = 0;
  std::uint8_t data_[2]{};
  std::size_t data_pos_ = 0;
  mutable std::mutex unmapped_mutex_;
  std::vector<std::string> unmapped_ring_;
};

}  // namespace cratebridge
